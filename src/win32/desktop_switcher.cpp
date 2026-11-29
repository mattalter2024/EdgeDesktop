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

#include <array>
#include <cstring>
#include <fstream>
#include <sstream>

namespace edgedesktop::win32 {

namespace {

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"EdgeDesktop";

INPUT MakeKeyInput(WORD vk, bool keyUp, bool extended) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (keyUp ? KEYEVENTF_KEYUP : 0);
    return in;
}

BOOL CALLBACK MonitorEnumCallback(HMONITOR hMonitor, HDC, LPRECT, LPARAM lParam) {
    auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(lParam);
    MONITORINFO mi{};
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
        list->push_back(info);
    }
    return TRUE;
}

bool IsShellOrDesktopWindow(HWND hwnd) {
    if (!hwnd) return true;
    if (hwnd == GetDesktopWindow() || hwnd == GetShellWindow()) {
        return true;
    }
    wchar_t className[128]{};
    if (GetClassNameW(hwnd, className, 128) > 0) {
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

bool SwitchVirtualDesktop(SwitchDirection direction) {
    if (direction == SwitchDirection::None) {
        return false;
    }

    WORD arrowVk = (direction == SwitchDirection::Previous) ? VK_LEFT : VK_RIGHT;

    // Release Alt/Shift transiently only if not held; do not clobber user keyboard state.
    // Send atomic Win + Ctrl + Arrow down & up sequence.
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
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumCallback, reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

bool IsAnyMouseButtonDown() {
    return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0 ||
           (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;
}

bool IsForegroundFullscreen() {
    QUERY_USER_NOTIFICATION_STATE state{};
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_BUSY ||
            state == QUNS_RUNNING_D3D_FULL_SCREEN ||
            state == QUNS_PRESENTATION_MODE) {
            return true;
        }
    }

    HWND fg = GetForegroundWindow();
    if (!fg || IsShellOrDesktopWindow(fg) || IsIconic(fg)) {
        return false;
    }

    // Check if foreground window covers its entire monitor without caption/border (borderless fullscreen)
    LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    if (hasCaption) {
        return false;
    }

    RECT winRect{};
    if (!GetWindowRect(fg, &winRect)) {
        return false;
    }

    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi)) {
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
