#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <string>

namespace edgedesktop::win32 {

constexpr UINT WM_TRAYICON = WM_APP + 10;

enum TrayCommand : UINT {
    kCmdOpenSettings = 40001,
    kCmdToggleEnabled = 40002,
    kCmdSwitchPrev = 40003,
    kCmdSwitchNext = 40004,
    kCmdExit = 40005
};

// Creates a crisp, vector-rendered Windows 11 virtual desktop icon handle.
// Caller owns the returned HICON and must destroy it with DestroyIcon.
HICON CreateAppIcon(int sizePx, bool enabled, COLORREF accentColor);

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    bool Initialize(HWND ownerHwnd, bool enabled, COLORREF accentColor, const std::wstring& tooltip);
    void Shutdown();

    void UpdateState(bool enabled, COLORREF accentColor, const std::wstring& tooltip);
    void ReaddAfterExplorerRestart();
    void ShowContextMenu(HWND ownerHwnd, bool enabled);

private:
    HWND ownerHwnd_ = nullptr;
    HICON hIcon_ = nullptr;
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
    bool enabled_ = true;
    COLORREF accentColor_ = RGB(0, 120, 212);
    std::wstring tooltip_;
};

}  // namespace edgedesktop::win32
