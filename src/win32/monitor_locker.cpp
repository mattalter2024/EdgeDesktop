#include "win32/monitor_locker.h"

#include <dwmapi.h>
#include <objbase.h>
#include <objectarray.h>
#include <servprov.h>

#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace edgedesktop::win32 {

namespace {

// Stable Windows 10 & Windows 11 (21H2–26H2) Shell COM CLSIDs & IIDs
constexpr GUID kClsidImmersiveShell = {
    0xC2F03A33, 0x21F5, 0x47FA, {0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39}};

constexpr GUID kClsidVirtualDesktopPinnedApps = {
    0xB5A399E7, 0x1C87, 0x46B8, {0x88, 0xE9, 0xFC, 0x57, 0x47, 0xB1, 0x71, 0xBD}};

constexpr GUID kIidApplicationViewCollection = {
    0x1841C6D7, 0x4F9D, 0x42C0, {0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5}};

constexpr GUID kIidVirtualDesktopPinnedApps = {
    0x4CE81583, 0x1E4C, 0x4632, {0xA6, 0x21, 0x07, 0xA5, 0x35, 0x43, 0x14, 0x8F}};

// Minimal ABI-exact COM vtable definitions matching Windows Shell
struct IApplicationViewCollection : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetViews(IObjectArray** array) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(IObjectArray** array) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(PCWSTR id, IObjectArray** array) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND hwnd, IUnknown** view) = 0;
};

struct IVirtualDesktopPinnedApps : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsAppIdPinned(PCWSTR appId, BOOL* pinned) = 0;
    virtual HRESULT STDMETHODCALLTYPE PinAppID(PCWSTR appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnpinAppID(PCWSTR appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsViewPinned(IUnknown* applicationView, BOOL* pinned) = 0;
    virtual HRESULT STDMETHODCALLTYPE PinView(IUnknown* applicationView) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnpinView(IUnknown* applicationView) = 0;
};

std::wstring Utf8ToWideLocal(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

bool IsRpcDisconnected(HRESULT hr) {
    return hr == RPC_E_DISCONNECTED ||
           hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
           hr == RPC_E_SERVER_DIED ||
           hr == RPC_E_SERVER_DIED_DNE;
}

bool IsIgnoredSystemOrAppWindow(HWND hwnd) {
    if (!hwnd) return true;
    if (hwnd == GetDesktopWindow() || hwnd == GetShellWindow()) return true;

    wchar_t className[128]{};
    if (GetClassNameW(hwnd, className, ARRAYSIZE(className)) > 0) {
        if (wcscmp(className, L"Progman") == 0 ||
            wcscmp(className, L"WorkerW") == 0 ||
            wcscmp(className, L"Shell_TrayWnd") == 0 ||
            wcscmp(className, L"Shell_SecondaryTrayWnd") == 0 ||
            wcscmp(className, L"EdgeDesktop_SettingsWnd") == 0 ||
            wcscmp(className, L"EdgeDesktop_OverlayWnd") == 0 ||
            wcscmp(className, L"EdgeDesktop_MsgWnd") == 0 ||
            wcscmp(className, L"Windows.UI.Core.CoreWindow") == 0) {
            return true;
        }
    }
    return false;
}

bool IsEligibleTopLevelWindow(HWND hwnd) {
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
        return false;
    }
    if (IsIgnoredSystemOrAppWindow(hwnd)) {
        return false;
    }

    // Skip owned popup/dialog windows (only pin main top-level application windows)
    if (GetWindow(hwnd, GW_OWNER) != nullptr) {
        return false;
    }

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_APPWINDOW) == 0) {
        return false;
    }
    if ((exStyle & WS_EX_NOACTIVATE) != 0 && (exStyle & WS_EX_APPWINDOW) == 0) {
        return false;
    }

    // Skip DWM-cloaked windows (critical: Windows 11 hides windows on OTHER virtual
    // desktops via DWM_CLOAKED_SHELL; we must never pull hidden windows onto this desktop!)
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked != 0) {
        return false;
    }

    // Skip minimized or zero-sized windows
    if (IsIconic(hwnd)) {
        return false;
    }
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) <= 1 || (rc.bottom - rc.top) <= 1) {
        return false;
    }

    return true;
}

std::wstring GetMonitorDeviceNameForWindow(HWND hwnd) {
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!mon) return {};
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        return {};
    }
    return std::wstring(mi.szDevice);
}

BOOL CALLBACK CollectVisibleWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* list = reinterpret_cast<std::vector<HWND>*>(lParam);
    if (IsEligibleTopLevelWindow(hwnd)) {
        list->push_back(hwnd);
    }
    return TRUE;
}

}  // namespace

MonitorDesktopLocker::~MonitorDesktopLocker() {
    Shutdown();
}

bool MonitorDesktopLocker::Initialize() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) {
        comInitialized_ = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        return false;
    }
    return AcquireInterfaces();
}

void MonitorDesktopLocker::Shutdown() {
    UnpinAllManagedWindows();
    ReleaseInterfaces();
    if (comInitialized_) {
        CoUninitialize();
        comInitialized_ = false;
    }
}

void MonitorDesktopLocker::Reconnect() {
    ReleaseInterfaces();
    AcquireInterfaces();
}

bool MonitorDesktopLocker::AcquireInterfaces() {
    ReleaseInterfaces();

    IServiceProvider* shellService = nullptr;
    HRESULT hr = CoCreateInstance(kClsidImmersiveShell,
                                  nullptr,
                                  CLSCTX_LOCAL_SERVER,
                                  IID_IServiceProvider,
                                  reinterpret_cast<void**>(&shellService));
    if (FAILED(hr) || !shellService) {
        return false;
    }

    IApplicationViewCollection* viewCol = nullptr;
    HRESULT hrViews = shellService->QueryService(
        kIidApplicationViewCollection,
        kIidApplicationViewCollection,
        reinterpret_cast<void**>(&viewCol));

    IVirtualDesktopPinnedApps* pinned = nullptr;
    HRESULT hrPinned = shellService->QueryService(
        kClsidVirtualDesktopPinnedApps,
        kIidVirtualDesktopPinnedApps,
        reinterpret_cast<void**>(&pinned));

    shellService->Release();

    if (FAILED(hrViews) || !viewCol || FAILED(hrPinned) || !pinned) {
        if (viewCol) viewCol->Release();
        if (pinned) pinned->Release();
        return false;
    }

    viewCollection_ = viewCol;
    pinnedApps_ = pinned;
    available_ = true;
    return true;
}

void MonitorDesktopLocker::ReleaseInterfaces() {
    if (pinnedApps_) {
        static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_)->Release();
        pinnedApps_ = nullptr;
    }
    if (viewCollection_) {
        static_cast<IApplicationViewCollection*>(viewCollection_)->Release();
        viewCollection_ = nullptr;
    }
    available_ = false;
}

bool MonitorDesktopLocker::IsWindowPinned(HWND hwnd, bool& outPinned) {
    outPinned = false;
    if (!available_ && !AcquireInterfaces()) {
        return false;
    }

    auto* views = static_cast<IApplicationViewCollection*>(viewCollection_);
    auto* pinned = static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_);

    IUnknown* appView = nullptr;
    HRESULT hr = views->GetViewForHwnd(hwnd, &appView);
    if (IsRpcDisconnected(hr)) {
        Reconnect();
        if (!available_) return false;
        views = static_cast<IApplicationViewCollection*>(viewCollection_);
        pinned = static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_);
        hr = views->GetViewForHwnd(hwnd, &appView);
    }
    if (FAILED(hr) || !appView) {
        return false;
    }

    BOOL isPinned = FALSE;
    hr = pinned->IsViewPinned(appView, &isPinned);
    appView->Release();

    if (FAILED(hr)) {
        return false;
    }
    outPinned = (isPinned != FALSE);
    return true;
}

bool MonitorDesktopLocker::PinWindow(HWND hwnd) {
    if (!available_ && !AcquireInterfaces()) {
        return false;
    }

    auto* views = static_cast<IApplicationViewCollection*>(viewCollection_);
    auto* pinned = static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_);

    IUnknown* appView = nullptr;
    HRESULT hr = views->GetViewForHwnd(hwnd, &appView);
    if (IsRpcDisconnected(hr)) {
        Reconnect();
        if (!available_) return false;
        views = static_cast<IApplicationViewCollection*>(viewCollection_);
        pinned = static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_);
        hr = views->GetViewForHwnd(hwnd, &appView);
    }
    if (FAILED(hr) || !appView) {
        return false;
    }

    BOOL alreadyPinned = FALSE;
    HRESULT hrCheck = pinned->IsViewPinned(appView, &alreadyPinned);
    bool success = false;
    if (SUCCEEDED(hrCheck)) {
        if (alreadyPinned) {
            // Already pinned (either by user or previously by us)
            success = true;
        } else {
            HRESULT hrPin = pinned->PinView(appView);
            if (SUCCEEDED(hrPin)) {
                pinnedByUs_.insert(hwnd);
                success = true;
            }
        }
    }

    appView->Release();
    return success;
}

bool MonitorDesktopLocker::UnpinWindow(HWND hwnd) {
    if (!available_ && !AcquireInterfaces()) {
        return false;
    }

    auto* views = static_cast<IApplicationViewCollection*>(viewCollection_);
    auto* pinned = static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_);

    IUnknown* appView = nullptr;
    HRESULT hr = views->GetViewForHwnd(hwnd, &appView);
    if (IsRpcDisconnected(hr)) {
        Reconnect();
        if (!available_) return false;
        views = static_cast<IApplicationViewCollection*>(viewCollection_);
        pinned = static_cast<IVirtualDesktopPinnedApps*>(pinnedApps_);
        hr = views->GetViewForHwnd(hwnd, &appView);
    }
    if (FAILED(hr) || !appView) {
        return false;
    }

    BOOL isPinned = FALSE;
    HRESULT hrCheck = pinned->IsViewPinned(appView, &isPinned);
    bool success = true;
    if (SUCCEEDED(hrCheck) && isPinned) {
        success = SUCCEEDED(pinned->UnpinView(appView));
    }

    appView->Release();
    return success;
}

void MonitorDesktopLocker::UnpinAllManagedWindows() {
    for (HWND hwnd : pinnedByUs_) {
        if (IsWindow(hwnd)) {
            UnpinWindow(hwnd);
        }
    }
    pinnedByUs_.clear();
}

void MonitorDesktopLocker::SyncLockedMonitors(const std::vector<std::string>& disabledMonitorIds) {
    // Fast path: if no monitors are locked, unpin anything we previously pinned and return
    if (disabledMonitorIds.empty()) {
        if (!pinnedByUs_.empty()) {
            UnpinAllManagedWindows();
        }
        return;
    }

    if (!available_ && !AcquireInterfaces()) {
        return;
    }

    std::unordered_set<std::wstring> lockedDevices;
    for (const auto& id : disabledMonitorIds) {
        std::wstring w = Utf8ToWideLocal(id);
        if (!w.empty()) {
            lockedDevices.insert(std::move(w));
        }
    }

    // 1. Prune closed windows and unpin any managed window that moved off a locked monitor
    std::vector<HWND> toUnpin;
    for (HWND hwnd : pinnedByUs_) {
        if (!IsWindow(hwnd)) {
            toUnpin.push_back(hwnd);
            continue;
        }
        std::wstring dev = GetMonitorDeviceNameForWindow(hwnd);
        if (dev.empty() || lockedDevices.find(dev) == lockedDevices.end()) {
            toUnpin.push_back(hwnd);
        }
    }
    for (HWND hwnd : toUnpin) {
        if (IsWindow(hwnd)) {
            UnpinWindow(hwnd);
        }
        pinnedByUs_.erase(hwnd);
    }

    // 2. Pin all currently visible top-level windows residing on any locked monitor
    std::vector<HWND> visibleWindows;
    EnumWindows(CollectVisibleWindowsProc, reinterpret_cast<LPARAM>(&visibleWindows));

    for (HWND hwnd : visibleWindows) {
        std::wstring dev = GetMonitorDeviceNameForWindow(hwnd);
        if (!dev.empty() && lockedDevices.find(dev) != lockedDevices.end()) {
            if (pinnedByUs_.find(hwnd) == pinnedByUs_.end()) {
                PinWindow(hwnd);
            }
        }
    }
}

}  // namespace edgedesktop::win32
