#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/edge_switch_engine.h"
#include "core/settings.h"
#include "win32/edge_overlay.h"
#include "win32/monitor_locker.h"
#include "win32/raw_input_tracker.h"
#include "win32/settings_window.h"
#include "win32/tray_icon.h"

namespace edgedesktop::win32 {

constexpr wchar_t kMessageWindowClassName[] = L"EdgeDesktop_MsgWnd";
constexpr UINT WM_APP_SHOW_SETTINGS = WM_APP + 25;

class App {
public:
    App() = default;
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    int Run(HINSTANCE hInstance, bool forceMinimized);

private:
    static LRESULT CALLBACK MsgWndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT MsgWndProc(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplySettings(const AppSettings& newSettings, bool saveToDisk);
    void RefreshMonitors();
    void SyncMonitorLocks();
    void PerformDesktopSwitch(SwitchDirection direction);
    void ExecuteAction(const EngineAction& action);
    void RunPointerTick();
    void SetHighFreqTimer(bool active);
    void RefreshTrayTooltip();
    std::wstring BuildTrayTooltip() const;

    HINSTANCE hInstance_ = nullptr;
    HWND msgHwnd_ = nullptr;
    UINT msgTaskbarCreated_ = 0;

    AppSettings settings_{};
    EdgeSwitchEngine engine_;
    MonitorDesktopLocker monitorLocker_;
    RawInputTracker rawInput_;
    EdgeOverlay overlay_;
    TrayIcon tray_;
    SettingsWindow settingsWnd_;

    COLORREF accentColor_ = RGB(0, 120, 212);
    bool highFreqTimerActive_ = false;
};

}  // namespace edgedesktop::win32
