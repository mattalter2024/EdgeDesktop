#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <unordered_set>
#include <vector>

namespace edgedesktop::win32 {

// Keeps selected (locked/disabled) monitors visually fixed across Windows 11 virtual
// desktop switches by automatically pinning top-level windows located on those monitors
// via Windows Shell's IVirtualDesktopPinnedApps COM interface, and cleanly unpinning
// them when moved back to an enabled monitor, when the monitor is unlocked, or on exit.
class MonitorDesktopLocker {
public:
    MonitorDesktopLocker() = default;
    ~MonitorDesktopLocker();

    MonitorDesktopLocker(const MonitorDesktopLocker&) = delete;
    MonitorDesktopLocker& operator=(const MonitorDesktopLocker&) = delete;

    // Initializes COM (STA) and acquires shell virtual-desktop pinning interfaces.
    bool Initialize();

    // Unpins any windows pinned by EdgeDesktop and releases COM interfaces.
    void Shutdown();

    // Re-acquires COM interfaces after an explorer.exe restart (TaskbarCreated).
    void Reconnect();

    // Synchronizes pinned window state against the current list of locked monitor device IDs
    // (e.g. "\\\\.\\DISPLAY2"). Safe to call frequently (before every desktop switch and
    // periodically on a background timer).
    void SyncLockedMonitors(const std::vector<std::string>& disabledMonitorIds);

    // Unpins all windows previously pinned by this class.
    void UnpinAllManagedWindows();

    bool IsAvailable() const { return available_; }

private:
    bool AcquireInterfaces();
    void ReleaseInterfaces();
    bool PinWindow(HWND hwnd);
    bool UnpinWindow(HWND hwnd);
    bool IsWindowPinned(HWND hwnd, bool& outPinned);

    bool comInitialized_ = false;
    bool available_ = false;

    void* viewCollection_ = nullptr;  // IApplicationViewCollection*
    void* pinnedApps_ = nullptr;      // IVirtualDesktopPinnedApps*

    std::unordered_set<HWND> pinnedByUs_;
};

}  // namespace edgedesktop::win32
