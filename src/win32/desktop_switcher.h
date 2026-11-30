#pragma once

#include "core/edge_switch_engine.h"
#include "core/monitor_geometry.h"
#include "core/settings.h"

#include <string>
#include <vector>

namespace edgedesktop::win32 {

// Switches Windows 11 virtual desktop using the native Win+Ctrl+Left/Right shortcut.
// When bypassRemoteDesktop is true and a Remote Desktop / VM client currently owns
// keyboard focus, cleanly releases focus back to the local Windows 11 host first so
// the local desktop switches instead of the remote session's desktop.
bool SwitchVirtualDesktop(SwitchDirection direction, bool bypassRemoteDesktop = true);

// Enumerates all active monitors with stable device IDs, friendly names, and bounds,
// sorted left-to-right for intuitive multi-monitor display.
std::vector<MonitorInfo> EnumerateMonitors();

// Returns true if any mouse button (left, right, middle, X1, X2) is currently pressed.
bool IsAnyMouseButtonDown();

// Returns true if the foreground window is a Remote Desktop or VM client (e.g. mstsc,
// Windows App / msrdc, Hyper-V vmconnect, VMware, VirtualBox, Citrix, Parsec, Moonlight).
bool IsForegroundRemoteDesktop();

// Returns true if a fullscreen application or game currently owns the foreground
// on the monitor containing cursorPos (or exclusive fullscreen globally).
bool IsForegroundFullscreen(Point cursorPos);

// Reads current cursor position in virtual screen coordinates.
Point GetCurrentCursorPosition();

// Moves the cursor to the given virtual screen coordinate.
void SetCurrentCursorPosition(Point p);

// Monotonic millisecond clock suitable for dwell & cooldown timing.
uint64_t GetNowMs();

// Settings persistence in %APPDATA%\EdgeDesktop\settings.json
std::wstring GetSettingsFilePath();
AppSettings LoadSettingsFromDisk();
bool SaveSettingsToDisk(const AppSettings& settings);

// Windows startup registration in HKCU\...\Run
bool SetStartWithWindows(bool enable);
bool GetStartWithWindows();

}  // namespace edgedesktop::win32
