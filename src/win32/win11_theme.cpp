#include "win32/win11_theme.h"

#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <cmath>

namespace edgedesktop::win32 {

namespace {

// Windows 11 DWM attribute constants (defined explicitly for cross-SDK compatibility)
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaSystemBackdropType = 38;

constexpr DWORD kDwmwcpRound = 2;
constexpr DWORD kDwmsbtMainWindow = 2;  // Mica

COLORREF AdjustBrightness(COLORREF c, float factor) {
    int r = static_cast<int>(std::round(GetRValue(c) * factor));
    int g = static_cast<int>(std::round(GetGValue(c) * factor));
    int b = static_cast<int>(std::round(GetBValue(c) * factor));
    r = std::max(0, std::min(255, r));
    g = std::max(0, std::min(255, g));
    b = std::max(0, std::min(255, b));
    return RGB(r, g, b);
}

bool IsColorBright(COLORREF c) {
    // Perceived luminance (Rec. 709)
    double lum = 0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c);
    return lum > 150.0;
}

}  // namespace

void EnablePerMonitorDpiAwareness() {
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = reinterpret_cast<SetDpiCtxFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
        if (fn && fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
            return;
        }
    }
    SetProcessDPIAware();
}

UINT GetWindowDpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 && hwnd) {
        auto fn = reinterpret_cast<GetDpiForWindowFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
        if (fn) {
            UINT dpi = fn(hwnd);
            if (dpi > 0) {
                return dpi;
            }
        }
    }
    HDC hdc = GetDC(hwnd);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) {
        ReleaseDC(hwnd, hdc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96u;
}

int ScaleDpi(int px, UINT dpi) {
    return MulDiv(px, static_cast<int>(dpi), 96);
}

bool IsSystemDarkMode() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0,
            KEY_READ,
            &key) == ERROR_SUCCESS) {
        DWORD value = 1;
        DWORD size = sizeof(value);
        DWORD type = 0;
        if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            RegCloseKey(key);
            return value == 0;
        }
        RegCloseKey(key);
    }
    return false;
}

COLORREF GetSystemAccentColor(bool darkMode) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\DWM",
                      0,
                      KEY_READ,
                      &key) == ERROR_SUCCESS) {
        DWORD abgr = 0;
        DWORD size = sizeof(abgr);
        DWORD type = 0;
        if (RegQueryValueExW(key, L"AccentColor", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&abgr), &size) == ERROR_SUCCESS &&
            type == REG_DWORD) {
            RegCloseKey(key);
            BYTE r = static_cast<BYTE>(abgr & 0xFF);
            BYTE g = static_cast<BYTE>((abgr >> 8) & 0xFF);
            BYTE b = static_cast<BYTE>((abgr >> 16) & 0xFF);
            COLORREF accent = RGB(r, g, b);
            // Ensure good legibility on dark surfaces
            if (darkMode && !IsColorBright(accent)) {
                accent = RGB(std::min(255, r + 55), std::min(255, g + 55), std::min(255, b + 55));
            }
            return accent;
        }
        RegCloseKey(key);
    }
    return darkMode ? RGB(96, 205, 255) : RGB(0, 103, 192);
}

ThemePalette GetCurrentThemePalette() {
    ThemePalette p;
    p.isDark = IsSystemDarkMode();
    p.accent = GetSystemAccentColor(p.isDark);
    p.accentHover = p.isDark ? AdjustBrightness(p.accent, 0.90f)
                             : AdjustBrightness(p.accent, 0.88f);
    p.textOnAccent = IsColorBright(p.accent) ? RGB(0, 0, 0) : RGB(255, 255, 255);

    if (p.isDark) {
        p.windowBg = RGB(32, 32, 32);
        p.cardBg = RGB(43, 43, 43);
        p.cardHoverBg = RGB(52, 52, 52);
        p.cardBorder = RGB(58, 58, 58);
        p.textPrimary = RGB(255, 255, 255);
        p.textSecondary = RGB(180, 180, 180);
        p.toggleOffTrack = RGB(158, 158, 158);
        p.toggleOffFill = RGB(39, 39, 39);
        p.sliderTrack = RGB(106, 106, 106);
        p.buttonBg = RGB(55, 55, 55);
        p.buttonHoverBg = RGB(66, 66, 66);
        p.buttonBorder = RGB(78, 78, 78);
        p.badgeActiveBg = RGB(24, 58, 36);
        p.badgeActiveText = RGB(108, 203, 95);
        p.badgePausedBg = RGB(67, 53, 25);
        p.badgePausedText = RGB(252, 225, 0);
    } else {
        p.windowBg = RGB(243, 243, 243);
        p.cardBg = RGB(255, 255, 255);
        p.cardHoverBg = RGB(248, 248, 248);
        p.cardBorder = RGB(229, 229, 229);
        p.textPrimary = RGB(26, 26, 26);
        p.textSecondary = RGB(96, 96, 96);
        p.toggleOffTrack = RGB(134, 134, 134);
        p.toggleOffFill = RGB(245, 245, 245);
        p.sliderTrack = RGB(196, 196, 196);
        p.buttonBg = RGB(251, 251, 251);
        p.buttonHoverBg = RGB(242, 242, 242);
        p.buttonBorder = RGB(204, 204, 204);
        p.badgeActiveBg = RGB(223, 246, 221);
        p.badgeActiveText = RGB(15, 123, 15);
        p.badgePausedBg = RGB(255, 244, 206);
        p.badgePausedText = RGB(157, 93, 0);
    }
    return p;
}

void ApplyWin11WindowStyle(HWND hwnd, bool darkMode) {
    if (!hwnd) return;

    BOOL dark = darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark));

    DWORD corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));

    // Request Windows 11 Mica backdrop on supported builds (Windows 11 22H2+)
    DWORD backdrop = kDwmsbtMainWindow;
    DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));

    SetWindowTheme(hwnd, darkMode ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

HFONT CreateFluentFont(UINT dpi, int pointSize, int weight) {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(pointSize, static_cast<int>(dpi), 72);
    lf.lfWeight = weight;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfCharSet = DEFAULT_CHARSET;
    // Segoe UI Variable Text is Windows 11's native UI font; Windows falls back to Segoe UI seamlessly
    lstrcpynW(lf.lfFaceName, L"Segoe UI Variable Text", LF_FACESIZE);
    HFONT font = CreateFontIndirectW(&lf);
    if (!font) {
        lstrcpynW(lf.lfFaceName, L"Segoe UI", LF_FACESIZE);
        font = CreateFontIndirectW(&lf);
    }
    return font;
}

}  // namespace edgedesktop::win32
