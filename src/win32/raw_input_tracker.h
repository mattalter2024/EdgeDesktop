#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/edge_switch_engine.h"

#include <functional>
#include <unordered_map>
#include <vector>

namespace edgedesktop::win32 {

struct RawMouseDelta {
    int dx = 0;
    int dy = 0;
    InputSource source = InputSource::Mouse;
};

class RawInputTracker {
public:
    using MouseCallback = std::function<void(const RawMouseDelta&)>;
    using TouchpadCallback = std::function<void(const TouchpadFrame&)>;

    RawInputTracker() = default;
    ~RawInputTracker();

    RawInputTracker(const RawInputTracker&) = delete;
    RawInputTracker& operator=(const RawInputTracker&) = delete;

    // Registers background Raw Input listeners for Precision Touchpad (HID 0x0D/0x05) and Mouse (0x01/0x02).
    bool Initialize(HWND messageHwnd, MouseCallback onMouse, TouchpadCallback onTouchpad);

    // Call on WM_INPUT.
    void HandleRawInput(HRAWINPUT hRawInput);

    // Call on WM_INPUT_DEVICE_CHANGE to refresh touchpad presence and clear stale caches.
    void RefreshDevices();

    bool HasPrecisionTouchpad() const { return hasPrecisionTouchpad_; }
    bool HasAnyTouchpad() const { return hasPrecisionTouchpad_ || hasLegacyTouchpad_; }

private:
    struct ContactCollectionCaps {
        USHORT linkCollection = 0;
        LONG xMin = 0;
        LONG xMax = 1;
        LONG yMin = 0;
        LONG yMax = 1;
        bool hasTipSwitch = false;
    };

    struct HidTouchpadCache {
        std::vector<BYTE> preparsedData;
        USHORT contactCountCollection = 0;
        bool hasContactCount = false;
        std::vector<ContactCollectionCaps> contacts;
    };

    HidTouchpadCache* GetOrBuildTouchpadCache(HANDLE hDevice);
    bool IsLegacyTouchpadMouse(HANDLE hDevice);
    void ParseTouchpadReport(HANDLE hDevice, const RAWHID& rawHid);

    MouseCallback onMouse_;
    TouchpadCallback onTouchpad_;

    bool hasPrecisionTouchpad_ = false;
    bool hasLegacyTouchpad_ = false;

    std::unordered_map<HANDLE, HidTouchpadCache> hidCache_;
    std::unordered_map<HANDLE, bool> legacyTouchpadCache_;
    std::vector<BYTE> rawInputBuffer_;
};

}  // namespace edgedesktop::win32
