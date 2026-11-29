#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>

namespace edgedesktop::win32 {

struct ThemePalette {
    bool isDark = false;
    COLORREF windowBg = RGB(243, 243, 243);
    COLORREF cardBg = RGB(255, 255, 255);
    COLORREF cardHoverBg = RGB(249, 249, 249);
    COLORREF cardBorder = RGB(229, 229, 229);
    COLORREF textPrimary = RGB(26, 26, 26);
    COLORREF textSecondary = RGB(96, 96, 96);
    COLORREF textOnAccent = RGB(255, 255, 255);
    COLORREF accent = RGB(0, 103, 192);
    COLORREF accentHover = RGB(0, 90, 170);
    COLORREF toggleOffTrack = RGB(138, 138, 138);
    COLORREF toggleOffFill = RGB(243, 243, 243);
    COLORREF sliderTrack = RGB(196, 196, 196);
    COLORREF buttonBg = RGB(251, 251, 251);
    COLORREF buttonHoverBg = RGB(243, 243, 243);
    COLORREF buttonBorder = RGB(204, 204, 204);
    COLORREF badgeActiveBg = RGB(223, 246, 221);
    COLORREF badgeActiveText = RGB(15, 123, 15);
    COLORREF badgePausedBg = RGB(255, 244, 206);
    COLORREF badgePausedText = RGB(157, 93, 0);
};

// Enables Per-Monitor DPI Awareness v2 for crisp rendering on Windows 11 displays.
void EnablePerMonitorDpiAwareness();

// Returns DPI for the given window (fallback 96).
UINT GetWindowDpi(HWND hwnd);

// Scales a logical pixel measurement (at 96 DPI) to physical pixels.
int ScaleDpi(int px, UINT dpi);

// Queries Windows 11 system dark/light theme preference for apps.
bool IsSystemDarkMode();

// Queries Windows 11 user accent color (with Fluent fallback).
COLORREF GetSystemAccentColor(bool darkMode);

// Builds a cohesive Windows 11 Fluent Design palette.
ThemePalette GetCurrentThemePalette();

// Applies Windows 11 dark titlebar, rounded corners, and Mica backdrop when supported.
void ApplyWin11WindowStyle(HWND hwnd, bool darkMode);

// Creates a Segoe UI Variable / Segoe UI font scaled for the given DPI.
HFONT CreateFluentFont(UINT dpi, int pointSize, int weight = FW_NORMAL);

}  // namespace edgedesktop::win32
