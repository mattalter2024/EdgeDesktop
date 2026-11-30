#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include "win32/desktop_switcher.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace edgedesktop::win32 {

namespace {

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"EdgeDesktop";

enum class RemoteDesktopKind {
    None = 0,
    MicrosoftRdp = 1,
    OtherRemoteOrVm = 2
};

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring ToLowerWide(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return out;
}

INPUT MakeKeyInput(WORD vk, bool keyUp, bool extended) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (keyUp ? KEYEVENTF_KEYUP : 0);
    return in;
}

std::wstring GetWindowProcessFileNameLower(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return {};

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};

    wchar_t path[MAX_PATH * 2]{};
    DWORD size = ARRAYSIZE(path);
    std::wstring result;
    if (QueryFullProcessImageNameW(hProc, 0, path, &size) && size > 0) {
        std::wstring full(path, size);
        size_t slash = full.find_last_of(L"\\/");
        result = ToLowerWide(slash != std::wstring::npos ? full.substr(slash + 1) : full);
    }
    CloseHandle(hProc);
    return result;
}

RemoteDesktopKind ClassifyRemoteDesktopWindow(HWND hwnd) {
    if (!hwnd) return RemoteDesktopKind::None;

    wchar_t className[128]{};
    if (GetClassNameW(hwnd, className, ARRAYSIZE(className)) > 0) {
        if (wcscmp(className, L"TscShellContainerClass") == 0 ||
            wcscmp(className, L"OPWindowClass") == 0 ||
            wcscmp(className, L"RAIL_WINDOW") == 0) {
            return RemoteDesktopKind::MicrosoftRdp;
        }
        if (wcscmp(className, L"VMUIFrame") == 0 ||
            wcscmp(className, L"VMPlayerFrame") == 0 ||
            wcscmp(className, L"Transparent Windows Client") == 0 ||
            wcscmp(className, L"VNCviewer") == 0) {
            return RemoteDesktopKind::OtherRemoteOrVm;
        }
    }

    std::wstring exe = GetWindowProcessFileNameLower(hwnd);
    if (exe.empty()) return RemoteDesktopKind::None;

    // Microsoft RDP / Windows App / Azure Virtual Desktop / Hyper-V VMConnect
    if (exe == L"mstsc.exe" ||
        exe == L"msrdc.exe" ||
        exe == L"msrdcw.exe" ||
        exe == L"vmconnect.exe" ||
        exe == L"windowsapp.exe" ||
        exe == L"remotedesktop.exe" ||
        exe == L"w365.exe") {
        return RemoteDesktopKind::MicrosoftRdp;
    }

    // Other Remote Desktop & VM clients that capture Win+Ctrl+Arrows
    if (exe == L"vmware.exe" ||
        exe == L"vmware-vmx.exe" ||
        exe == L"vmplayer.exe" ||
        exe == L"virtualboxvm.exe" ||
        exe == L"wfica32.exe" ||
        exe == L"cdviewer.exe" ||
        exe == L"parsecd.exe" ||
        exe == L"moonlight.exe" ||
        exe == L"rustdesk.exe" ||
        exe == L"anydesk.exe" ||
        exe == L"teamviewer.exe" ||
        exe == L"vncviewer.exe" ||
        exe == L"tvnviewer.exe" ||
        exe == L"nxplayer.bin" ||
        exe.rfind(L"qemu-system-", 0) == 0) {
        return RemoteDesktopKind::OtherRemoteOrVm;
    }

    return RemoteDesktopKind::None;
}

void ReleaseRemoteDesktopKeyboardCapture(HWND rdpHwnd, RemoteDesktopKind kind) {
    if (!rdpHwnd || kind == RemoteDesktopKind::None) return;

    // Step 1: Cleanly shift foreground focus to the local Windows 11 Taskbar so the
    // remote client receives WM_ACTIVATE(WA_INACTIVE) and releases its keyboard hook.
    HWND localTarget = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!localTarget) {
        localTarget = FindWindowW(L"Shell_SecondaryTrayWnd", nullptr);
    }

    if (localTarget) {
        DWORD fgThread = GetWindowThreadProcessId(rdpHwnd, nullptr);
        DWORD curThread = GetCurrentThreadId();
        bool attached = false;
        if (fgThread != 0 && fgThread != curThread) {
            attached = (AttachThreadInput(curThread, fgThread, TRUE) != FALSE);
        }

        SetForegroundWindow(localTarget);
        BringWindowToTop(localTarget);
        SwitchToThisWindow(localTarget, TRUE);

        if (attached) {
            AttachThreadInput(curThread, fgThread, FALSE);
        }

        // Wait briefly for focus handoff and remote hook release
        for (int i = 0; i < 6; ++i) {
            Sleep(10);
            if (GetForegroundWindow() != rdpHwnd) {
                Sleep(20);
                return;
            }
        }
    }

    // Step 2: Fallback for elevated/stubborn Microsoft RDP sessions — send Microsoft's
    // official host-focus escape chord (Ctrl+Alt+Home) to break out of the remote session.
    if (GetForegroundWindow() == rdpHwnd && kind == RemoteDesktopKind::MicrosoftRdp) {
        std::array<INPUT, 6> escapeInputs{};
        escapeInputs[0] = MakeKeyInput(VK_LCONTROL, false, false);
        escapeInputs[1] = MakeKeyInput(VK_LMENU, false, false);
        escapeInputs[2] = MakeKeyInput(VK_HOME, false, true);
        escapeInputs[3] = MakeKeyInput(VK_HOME, true, true);
        escapeInputs[4] = MakeKeyInput(VK_LMENU, true, false);
        escapeInputs[5] = MakeKeyInput(VK_LCONTROL, true, false);
        SendInput(static_cast<UINT>(escapeInputs.size()), escapeInputs.data(), sizeof(INPUT));
        Sleep(55);
        if (localTarget) {
            SetForegroundWindow(localTarget);
            Sleep(15);
        }
    }
}

// Queries real EDID friendly monitor names (e.g. "DELL U2723QE") mapped by GDI device name ("\\.\DISPLAY1").
std::unordered_map<std::wstring, std::wstring> QueryFriendlyMonitorNames() {
    std::unordered_map<std::wstring, std::wstring> result;
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS ||
        pathCount == 0) {
        return result;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                           &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
        return result;
    }

    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
        sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sourceName.header.size = sizeof(sourceName);
        sourceName.header.adapterId = paths[i].sourceInfo.adapterId;
        sourceName.header.id = paths[i].sourceInfo.id;

        DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
        targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        targetName.header.size = sizeof(targetName);
        targetName.header.adapterId = paths[i].targetInfo.adapterId;
        targetName.header.id = paths[i].targetInfo.id;

        if (DisplayConfigGetDeviceInfo(&sourceName.header) == ERROR_SUCCESS &&
            DisplayConfigGetDeviceInfo(&targetName.header) == ERROR_SUCCESS) {
            std::wstring gdiName(sourceName.viewGdiDeviceName);
            std::wstring friendly(targetName.monitorFriendlyDeviceName);
            if (!gdiName.empty() && !friendly.empty()) {
                result[gdiName] = friendly;
            }
        }
    }
    return result;
}

struct EnumMonitorContext {
    std::vector<MonitorInfo>* list = nullptr;
    const std::unordered_map<std::wstring, std::wstring>* friendlyNames = nullptr;
};

BOOL CALLBACK MonitorEnumCallback(HMONITOR hMonitor, HDC, LPRECT, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumMonitorContext*>(lParam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMonitor, &mi)) {
        MonitorInfo info;
        info.bounds = Rect{
            static_cast<int>(mi.rcMonitor.left),
            static_cast<int>(mi.rcMonitor.top),
            static_cast<int>(mi.rcMonitor.right),
            static_cast<int>(mi.rcMonitor.bottom)
        };
        info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

        std::wstring deviceName(mi.szDevice);
        info.id = WideToUtf8(deviceName);

        std::wstring friendly;
        if (ctx->friendlyNames) {
            auto it = ctx->friendlyNames->find(deviceName);
            if (it != ctx->friendlyNames->end()) {
                friendly = it->second;
            }
        }
        if (friendly.empty()) {
            DISPLAY_DEVICEW dd{};
            dd.cb = sizeof(dd);
            if (EnumDisplayDevicesW(mi.szDevice, 0, &dd, 0) && dd.DeviceString[0] != L'\0') {
                std::wstring candidate(dd.DeviceString);
                if (candidate != L"Generic PnP Monitor" && candidate != L"Generic Non-PnP Monitor") {
                    friendly = candidate;
                }
            }
        }
        info.name = WideToUtf8(friendly);
        ctx->list->push_back(std::move(info));
    }
    return TRUE;
}

bool IsShellOrDesktopWindow(HWND hwnd) {
    if (!hwnd) return true;
    if (hwnd == GetDesktopWindow() || hwnd == GetShellWindow()) {
        return true;
    }
    wchar_t className[128]{};
    if (GetClassNameW(hwnd, className, ARRAYSIZE(className)) > 0) {
        if (wcscmp(className, L"Progman") == 0 ||
            wcscmp(className, L"WorkerW") == 0 ||
            wcscmp(className, L"Shell_TrayWnd") == 0 ||
            wcscmp(className, L"Shell_SecondaryTrayWnd") == 0 ||
            wcscmp(className, L"EdgeDesktop_SettingsWnd") == 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool SwitchVirtualDesktop(SwitchDirection direction, bool bypassRemoteDesktop) {
    if (direction == SwitchDirection::None) {
        return false;
    }

    if (bypassRemoteDesktop) {
        HWND fg = GetForegroundWindow();
        RemoteDesktopKind kind = ClassifyRemoteDesktopWindow(fg);
        if (kind != RemoteDesktopKind::None) {
            ReleaseRemoteDesktopKeyboardCapture(fg, kind);
        }
    }

    WORD arrowVk = (direction == SwitchDirection::Previous) ? VK_LEFT : VK_RIGHT;

    // Send atomic Win + Ctrl + Arrow down & up sequence to the local Windows 11 host.
    std::array<INPUT, 6> inputs{};
    inputs[0] = MakeKeyInput(VK_LWIN, false, true);
    inputs[1] = MakeKeyInput(VK_LCONTROL, false, false);
    inputs[2] = MakeKeyInput(arrowVk, false, true);
    inputs[3] = MakeKeyInput(arrowVk, true, true);
    inputs[4] = MakeKeyInput(VK_LCONTROL, true, false);
    inputs[5] = MakeKeyInput(VK_LWIN, true, true);

    UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    return sent == inputs.size();
}

std::vector<MonitorInfo> EnumerateMonitors() {
    std::vector<MonitorInfo> monitors;
    auto friendlyNames = QueryFriendlyMonitorNames();
    EnumMonitorContext ctx{&monitors, &friendlyNames};
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumCallback, reinterpret_cast<LPARAM>(&ctx));

    // Sort left-to-right, then top-to-bottom so Display 1, 2, 3 match physical layout
    std::sort(monitors.begin(), monitors.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.bounds.left != b.bounds.left) return a.bounds.left < b.bounds.left;
        if (a.bounds.top != b.bounds.top) return a.bounds.top < b.bounds.top;
        return a.id < b.id;
    });

    // Assign crisp user-facing display labels
    for (size_t i = 0; i < monitors.size(); ++i) {
        std::string base = "Display " + std::to_string(i + 1);
        if (!monitors[i].name.empty()) {
            monitors[i].name = base + " (" + monitors[i].name + ")";
        } else {
            monitors[i].name = base;
        }
        if (monitors[i].id.empty()) {
            monitors[i].id = "MONITOR_" + std::to_string(i + 1);
        }
    }

    return monitors;
}

bool IsAnyMouseButtonDown() {
    return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;
}

bool IsForegroundRemoteDesktop() {
    return ClassifyRemoteDesktopWindow(GetForegroundWindow()) != RemoteDesktopKind::None;
}

bool IsForegroundFullscreen(Point cursorPos) {
    HWND fg = GetForegroundWindow();
    if (!fg || IsShellOrDesktopWindow(fg) || IsIconic(fg)) {
        return false;
    }

    // Check which monitor the foreground window and cursor are on
    POINT pt{cursorPos.x, cursorPos.y};
    HMONITOR cursorMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);

    // If the fullscreen app is on a different monitor than the cursor, don't block other monitors
    if (cursorMon && fgMon && cursorMon != fgMon) {
        return false;
    }

    QUERY_USER_NOTIFICATION_STATE state{};
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_BUSY ||
            state == QUNS_RUNNING_D3D_FULL_SCREEN ||
            state == QUNS_PRESENTATION_MODE) {
            return true;
        }
    }

    // Check if foreground window covers its entire monitor without a standard caption
    LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    if (hasCaption) {
        return false;
    }

    RECT winRect{};
    if (!GetWindowRect(fg, &winRect)) {
        return false;
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!fgMon || !GetMonitorInfoW(fgMon, &mi)) {
        return false;
    }

    return winRect.left <= mi.rcMonitor.left &&
           winRect.top <= mi.rcMonitor.top &&
           winRect.right >= mi.rcMonitor.right &&
           winRect.bottom >= mi.rcMonitor.bottom;
}

Point GetCurrentCursorPosition() {
    POINT pt{};
    GetCursorPos(&pt);
    return Point{static_cast<int>(pt.x), static_cast<int>(pt.y)};
}

void SetCurrentCursorPosition(Point p) {
    SetCursorPos(p.x, p.y);
}

uint64_t GetNowMs() {
    return static_cast<uint64_t>(GetTickCount64());
}

std::wstring GetSettingsFilePath() {
    wchar_t appDataPath[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appDataPath))) {
        std::wstring dir = std::wstring(appDataPath) + L"\\EdgeDesktop";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\settings.json";
    }
    return L"EdgeDesktop.settings.json";
}

AppSettings LoadSettingsFromDisk() {
    AppSettings settings;
    std::wstring path = GetSettingsFilePath();

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        settings.startWithWindows = GetStartWithWindows();
        settings.Clamp();
        return settings;
    }

    LARGE_INTEGER fileSize{};
    if (GetFileSizeEx(hFile, &fileSize) && fileSize.QuadPart > 0 && fileSize.QuadPart < 1024 * 1024) {
        std::string content(static_cast<size_t>(fileSize.QuadPart), '\0');
        DWORD bytesRead = 0;
        if (ReadFile(hFile, content.data(), static_cast<DWORD>(content.size()), &bytesRead, nullptr)) {
            content.resize(bytesRead);
            DeserializeSettingsJson(content, settings);
        }
    }
    CloseHandle(hFile);

    // Keep startup checkbox synchronized with actual Windows Registry Run entry
    settings.startWithWindows = GetStartWithWindows();
    settings.Clamp();
    return settings;
}

bool SaveSettingsToDisk(const AppSettings& settings) {
    std::string json = SerializeSettingsJson(settings);
    std::wstring path = GetSettingsFilePath();

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD written = 0;
    BOOL ok = WriteFile(hFile, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
    CloseHandle(hFile);
    return ok && written == json.size();
}

bool SetStartWithWindows(bool enable) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }

    bool result = false;
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::wstring cmd = L"\"" + std::wstring(exePath) + L"\" --minimized";
            result = (RegSetValueExW(
                          key,
                          kRunValueName,
                          0,
                          REG_SZ,
                          reinterpret_cast<const BYTE*>(cmd.c_str()),
                          static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
        }
    } else {
        LONG err = RegDeleteValueW(key, kRunValueName);
        result = (err == ERROR_SUCCESS || err == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(key);
    return result;
}

bool GetStartWithWindows() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG err = RegQueryValueExW(key, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(key);
    return err == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > 0;
}

}  // namespace edgedesktop::win32
