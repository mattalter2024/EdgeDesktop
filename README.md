# EdgeDesktop — Windows 11 Virtual Desktop Edge & Touchpad Switcher

A lightweight, native **Windows 11** desktop utility (C++20 / Win32 / DWM Mica / GDI+ / HID Raw Input) that switches virtual desktops when your mouse or touchpad pointer reaches the edge of the screen, with full Windows Precision Touchpad support and configurable edge dwell timing.

## Features

- **Mouse Screen-Edge Switching**
  - Configurable **Edge Dwell Time** (`50 ms – 2000 ms`, default `350 ms`) — control exactly how long the cursor must stay on the edge before switching.
  - Configurable **Switch Cooldown** (`100 ms – 2500 ms`), **Edge Trigger Zone Width** (`1 – 16 px`), and **Left / Right Edge** toggles.
  - **Multi-Monitor Aware**: Automatically detects true outer monitor edges across side-by-side, offset, and negative-coordinate multi-monitor setups without triggering on shared internal monitor boundaries.
  - **Corner Dead Zone** (`0 – 240 px`, default `80 px`): Protects the Close (`X`) button, Start menu, Widgets, and Notification Center from accidental switches.
  - **Post-Switch Cursor Behavior**: Choose between **Bounce Back** (nudge inward), **Wrap Opposite Edge** (seamless wrap-around), or **Stay (Require Leave)**.

- **Native Windows 11 Touchpad Support**
  - Direct **Windows Precision Touchpad HID Raw Input** (`UsagePage 0x0D / Usage 0x05`) plus legacy touchpad detection (`Synaptics`, `ELAN`, `ALPS`, etc.).
  - **Separate Touchpad Edge Dwell Time** (`50 ms – 2000 ms`, default `250 ms`) independent of mouse dwell time.
  - **Touchpad Edge Push-Through**: Keep sliding your finger past the screen edge to surge the indicator and trigger a switch faster.
  - **Precision Touchpad Multi-Finger Horizontal Swipe**: Optional 3-finger or 4-finger horizontal swipe with natural/inverted direction toggle.

- **Windows 11 Native Look & Smart Guards**
  - Native Windows 11 Fluent Settings window with **DWM Mica** backdrop, rounded corners, Per-Monitor DPI v2 scaling, and live Light/Dark + Windows Accent Color synchronization.
  - Translucent, click-through **Edge Progress Indicator** along the active screen edge.
  - **Preserve Windows 11 Snap Assist**: Automatically pauses edge switching while holding any mouse button (e.g. dragging a window to snap).
  - **Fullscreen Guard**: Automatically suspends switching in fullscreen games and videos.
  - Runs cleanly in the **System Tray**, supports **Start with Windows**, and persists all settings to `%APPDATA%\EdgeDesktop\settings.json`.

## Running the Prebuilt Executable

The standalone x64 Windows 11 binary (zero external runtime dependencies) is compiled at:

```
build-win64/EdgeDesktop.exe
```

Double-click `EdgeDesktop.exe` on Windows 11:
- On first launch, the Settings window opens so you can configure dwell times and touchpad preferences.
- Closing the Settings window minimizes it to the System Tray (click the tray icon to reopen Settings, or right-click to pause/switch/exit).

> **Tip:** Make sure you have at least 2 Virtual Desktops created in Windows 11 (`Win + Ctrl + D` to add a new virtual desktop, or `Win + Tab` to view Task View).

## Building from Source

### On Windows 11 (Visual Studio / MSVC + CMake)
```bat
build.bat
```
Output: `build-msvc\Release\EdgeDesktop.exe`

### Cross-Compiling for Windows 11 on Linux (MinGW-w64)
```bash
cmake -S . -B build-win64 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DEDGEDESKTOP_BUILD_TESTS=OFF
cmake --build build-win64 --parallel
```

### Running Core Unit Tests (Linux or Windows)
```bash
cmake -S . -B build-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```

## Project Structure

- `src/core/` — Cross-platform C++20 core engine (`settings`, `monitor_geometry`, `edge_switch_engine`)
- `src/win32/` — Native Windows 11 platform layer (`app`, `desktop_switcher`, `raw_input_tracker`, `edge_overlay`, `tray_icon`, `settings_window`, `win11_theme`)
- `resources/` — Windows 11 Per-Monitor DPI v2 manifest, version info resource, and multi-resolution `.ico`
- `tests/` — Deterministic C++20 unit test suite
