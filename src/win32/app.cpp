#include "win32/app.h"
#include "win32/desktop_switcher.h"
#include "win32/win11_theme.h"

#include <sstream>

namespace edgedesktop::win32 {

namespace {

constexpr UINT_PTR kTimerHighFreqId = 1;
constexpr UINT_PTR kTimerIdlePollId = 2;
constexpr UINT_PTR kTimerMonitorLockSyncId = 3;
constexpr UINT kHighFreqIntervalMs = 16;
constexpr UINT kIdlePollIntervalMs = 120;
constexpr UINT kMonitorLockSyncIntervalMs = 500;

}  // namespace

App::~App() {
    SetHighFreqTimer(false);
    if (msgHwnd_) {
        KillTimer(msgHwnd_, kTimerIdlePollId);
        KillTimer(msgHwnd_, kTimerMonitorLockSyncId);
    }
    monitorLocker_.Shutdown();
    overlay_.Shutdown();
    settingsWnd_.Shutdown();
    tray_.Shutdown();
    if (msgHwnd_) {
        DestroyWindow(msgHwnd_);
        msgHwnd_ = nullptr;
    }
}

int App::Run(HINSTANCE hInstance, bool forceMinimized) {
    hInstance_ = hInstance;
    EnablePerMonitorDpiAwareness();
    monitorLocker_.Initialize();

    bool firstRun = (GetFileAttributesW(GetSettingsFilePath().c_str()) == INVALID_FILE_ATTRIBUTES);
    settings_ = LoadSettingsFromDisk();
    accentColor_ = GetSystemAccentColor(IsSystemDarkMode());

    auto monitors = EnumerateMonitors();
    engine_.SetSettings(settings_);
    engine_.SetMonitors(monitors);
    SyncMonitorLocks();

    // Register hidden top-level message window (needs non-HWND_MESSAGE to receive WM_DISPLAYCHANGE / WM_SETTINGCHANGE)
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MsgWndProcStatic;
    wc.hInstance = hInstance_;
    wc.lpszClassName = kMessageWindowClassName;
    RegisterClassExW(&wc);

    msgTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");

    msgHwnd_ = CreateWindowExW(
        0,
        kMessageWindowClassName,
        L"EdgeDesktopMessageWindow",
        WS_OVERLAPPED,
        0, 0, 0, 0,
        nullptr, nullptr, hInstance_, this);

    if (!msgHwnd_) {
        return 1;
    }

    // Initialize Raw Input (Precision Touchpad + Mouse)
    rawInput_.Initialize(
        msgHwnd_,
        [this](const RawMouseDelta& delta) {
            engine_.OnRawPointerDelta(delta.dx, delta.dy, delta.source, GetNowMs());
            RunPointerTick();
        },
        [this](const TouchpadFrame& frame) {
            PointerContext ctx;
            ctx.cursorPos = GetCurrentCursorPosition();
            ctx.mouseButtonDown = IsAnyMouseButtonDown();
            ctx.inRemoteDesktop = IsForegroundRemoteDesktop();
            ctx.inFullscreenApp = settings_.pauseInFullscreenApps
                                      ? IsForegroundFullscreen(ctx.cursorPos)
                                      : false;
            EngineAction action = engine_.OnTouchpadFrame(frame, ctx, GetNowMs());
            ExecuteAction(action);
            if (frame.contactCount > 0) {
                RunPointerTick();
            }
        });

    overlay_.Initialize(hInstance_);
    tray_.Initialize(msgHwnd_, settings_.enabled, accentColor_, BuildTrayTooltip());

    SettingsWindow::Callbacks cbs;
    cbs.onSettingsChanged = [this](const AppSettings& updated) {
        ApplySettings(updated, true);
    };
    cbs.onTestSwitch = [this](SwitchDirection dir) {
        PerformDesktopSwitch(dir);
    };
    cbs.onRefreshMonitors = [this]() {
        RefreshMonitors();
    };
    cbs.onRequestExit = [this]() {
        PostQuitMessage(0);
    };

    settingsWnd_.Initialize(hInstance_,
                            settings_,
                            monitors,
                            rawInput_.HasPrecisionTouchpad(),
                            rawInput_.HasAnyTouchpad(),
                            std::move(cbs));

    // Start lightweight idle poll timer (handles RDP / accessibility pointer tools)
    // and periodic locked-monitor window pin sync (keeps locked displays fixed even on Win+Ctrl+Arrows)
    SetTimer(msgHwnd_, kTimerIdlePollId, kIdlePollIntervalMs, nullptr);
    SetTimer(msgHwnd_, kTimerMonitorLockSyncId, kMonitorLockSyncIntervalMs, nullptr);

    // Show Settings on first run or when not set to start minimized
    if (!forceMinimized && (firstRun || !settings_.startMinimizedToTray)) {
        settingsWnd_.ShowAndFocus();
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK App::MsgWndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->msgHwnd_ = hwnd;
    } else {
        self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->MsgWndProc(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT App::MsgWndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msgTaskbarCreated_ != 0 && msg == msgTaskbarCreated_) {
        tray_.ReaddAfterExplorerRestart();
        monitorLocker_.Reconnect();
        SyncMonitorLocks();
        return 0;
    }

    switch (msg) {
        case WM_INPUT:
            rawInput_.HandleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
            return 0;

        case WM_INPUT_DEVICE_CHANGE:
            rawInput_.RefreshDevices();
            settingsWnd_.UpdateHardwareStatus(
                rawInput_.HasPrecisionTouchpad(), rawInput_.HasAnyTouchpad());
            return 0;

        case WM_TIMER:
            if (wParam == kTimerHighFreqId || wParam == kTimerIdlePollId) {
                RunPointerTick();
            } else if (wParam == kTimerMonitorLockSyncId) {
                SyncMonitorLocks();
            }
            return 0;

        case WM_DISPLAYCHANGE:
            RefreshMonitors();
            return 0;

        case WM_SETTINGCHANGE:
            accentColor_ = GetSystemAccentColor(IsSystemDarkMode());
            settingsWnd_.RefreshTheme();
            RefreshTrayTooltip();
            return 0;

        case WM_APP_SHOW_SETTINGS:
            settingsWnd_.ShowAndFocus();
            return 0;

        case WM_TRAYICON: {
            UINT notifyEvent = LOWORD(lParam);
            if (notifyEvent == WM_LBUTTONUP || notifyEvent == WM_LBUTTONDBLCLK ||
                notifyEvent == NIN_SELECT || notifyEvent == NIN_KEYSELECT) {
                settingsWnd_.ShowAndFocus();
            } else if (notifyEvent == WM_RBUTTONUP || notifyEvent == WM_CONTEXTMENU) {
                tray_.ShowContextMenu(msgHwnd_, settings_.enabled);
            }
            return 0;
        }

        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case kCmdOpenSettings:
                    settingsWnd_.ShowAndFocus();
                    break;
                case kCmdToggleEnabled: {
                    AppSettings next = settings_;
                    next.enabled = !next.enabled;
                    ApplySettings(next, true);
                    settingsWnd_.UpdateSettings(settings_);
                    break;
                }
                case kCmdSwitchPrev:
                    PerformDesktopSwitch(SwitchDirection::Previous);
                    break;
                case kCmdSwitchNext:
                    PerformDesktopSwitch(SwitchDirection::Next);
                    break;
                case kCmdExit:
                    PostQuitMessage(0);
                    break;
                default:
                    break;
            }
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }

    return DefWindowProcW(msgHwnd_, msg, wParam, lParam);
}

void App::ApplySettings(const AppSettings& newSettings, bool saveToDisk) {
    bool startupChanged = (newSettings.startWithWindows != settings_.startWithWindows);
    settings_ = newSettings;
    settings_.Clamp();

    engine_.SetSettings(settings_);
    SyncMonitorLocks();

    if (!settings_.enabled || !settings_.showEdgeIndicator) {
        overlay_.Hide();
    }

    if (startupChanged) {
        SetStartWithWindows(settings_.startWithWindows);
    }

    if (saveToDisk) {
        SaveSettingsToDisk(settings_);
    }

    RefreshTrayTooltip();
}

void App::RefreshMonitors() {
    auto monitors = EnumerateMonitors();
    engine_.SetMonitors(monitors);
    settingsWnd_.UpdateMonitors(monitors);
    SyncMonitorLocks();
    overlay_.Hide();
    SetHighFreqTimer(false);
}

void App::SyncMonitorLocks() {
    if (!settings_.enabled) {
        monitorLocker_.UnpinAllManagedWindows();
        return;
    }
    monitorLocker_.SyncLockedMonitors(settings_.disabledMonitorIds);
}

void App::PerformDesktopSwitch(SwitchDirection direction) {
    if (direction == SwitchDirection::None) return;
    // Ensure any recently opened or moved windows on locked monitors are pinned
    // immediately before Windows 11 switches virtual desktops.
    SyncMonitorLocks();
    SwitchVirtualDesktop(direction, settings_.allowSwitchOverRemoteDesktop);
}

void App::RunPointerTick() {
    PointerContext ctx;
    ctx.cursorPos = GetCurrentCursorPosition();
    ctx.mouseButtonDown = IsAnyMouseButtonDown();
    ctx.inRemoteDesktop = IsForegroundRemoteDesktop();
    ctx.inFullscreenApp = settings_.pauseInFullscreenApps
                              ? IsForegroundFullscreen(ctx.cursorPos)
                              : false;

    EngineAction action = engine_.OnPointerTick(ctx, GetNowMs());
    ExecuteAction(action);
}

void App::ExecuteAction(const EngineAction& action) {
    if (action.switchDirection != SwitchDirection::None) {
        PerformDesktopSwitch(action.switchDirection);
        if (action.warpCursorTo.has_value()) {
            SetCurrentCursorPosition(*action.warpCursorTo);
        }
    }

    if (settings_.showEdgeIndicator && action.overlay.visible) {
        overlay_.Update(action.overlay, accentColor_);
    } else {
        overlay_.Hide();
    }

    SetHighFreqTimer(action.needsHighFreqTimer);
}

void App::SetHighFreqTimer(bool active) {
    if (!msgHwnd_) return;
    if (active && !highFreqTimerActive_) {
        SetTimer(msgHwnd_, kTimerHighFreqId, kHighFreqIntervalMs, nullptr);
        highFreqTimerActive_ = true;
    } else if (!active && highFreqTimerActive_) {
        KillTimer(msgHwnd_, kTimerHighFreqId);
        highFreqTimerActive_ = false;
    }
}

void App::RefreshTrayTooltip() {
    tray_.UpdateState(settings_.enabled, accentColor_, BuildTrayTooltip());
}

std::wstring App::BuildTrayTooltip() const {
    std::wostringstream oss;
    oss << L"EdgeDesktop \u2014 " << (settings_.enabled ? L"Active" : L"Paused");
    if (settings_.enabled) {
        oss << L" (Mouse: " << settings_.mouseDwellMs << L"ms";
        if (settings_.touchpadEnabled) {
            int tpMs = settings_.useSeparateTouchpadDwell
                           ? settings_.touchpadDwellMs
                           : settings_.mouseDwellMs;
            oss << L", Touchpad: " << tpMs << L"ms";
        }
        oss << L")";
    }
    return oss.str();
}

}  // namespace edgedesktop::win32
