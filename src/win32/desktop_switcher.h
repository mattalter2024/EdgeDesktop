#pragma once

#include "core/edge_switch_engine.h"
#include "core/monitor_geometry.h"
#include "core/settings.h"

#include <string>
#include <vector>

namespace edgedesktop::win32 {

// Switches Windows 11 virtual desktop using the native Win+Ctrl+Left/Right shortcut.
bool SwitchVirtualDesktop(SwitchDirection direction);

// Enumerates all active monitors with physical virtual-screen coordinates.
std::vector<MonitorInfo> EnumerateMonitors();

// Returns true if any mouse button (left, right, middle, X1, X2) is currently pressed.
bool IsAnyMouseButtonDown();

// Returns true if a fullscreen application or game currently owns the foreground.
bool IsForegroundFullscreen();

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
