#pragma once

#include <cstdint>
#include <string>

namespace edgedesktop {

enum class AfterSwitchBehavior : int {
    BounceBack = 0,       // Gently nudge cursor inward from the edge
    WrapOpposite = 1,     // Wrap cursor to the opposite outer edge
    StayRequireLeave = 2  // Keep cursor in place; require leaving edge before re-arming
};

struct AppSettings {
    // Master toggle
    bool enabled = true;

    // Mouse edge settings
    int mouseDwellMs = 350;          // 50..3000 ms
    int edgeThresholdPx = 2;         // 1..24 px
    int cornerDeadZonePx = 80;       // 0..300 px
    bool enableLeftEdge = true;
    bool enableRightEdge = true;
    int cooldownMs = 500;            // 100..3000 ms
    AfterSwitchBehavior afterSwitch = AfterSwitchBehavior::BounceBack;
    int bounceDistancePx = 24;       // 8..120 px

    // Smart guards & feedback
    bool pauseWhenMouseButtonDown = true;
    bool pauseInFullscreenApps = true;
    bool showEdgeIndicator = true;

    // Touchpad settings
    bool touchpadEnabled = true;
    bool useSeparateTouchpadDwell = true;
    int touchpadDwellMs = 250;       // 50..3000 ms
    bool touchpadEdgePushEnabled = true;
    int touchpadPushThreshold = 45;  // 10..200 raw delta units
    bool touchpadSwipeGestureEnabled = true;
    int touchpadSwipeFingers = 3;    // 3 or 4 fingers
    bool invertTouchpadDirection = false;

    // System integration
    bool startWithWindows = false;
    bool startMinimizedToTray = true;

    void Clamp();
    bool operator==(const AppSettings& other) const = default;
};

// Serialize settings to formatted JSON (UTF-8).
std::string SerializeSettingsJson(const AppSettings& settings);

// Deserialize settings from JSON (UTF-8). Missing keys retain default values.
// Returns true if parsing found a valid JSON object; false on malformed input.
bool DeserializeSettingsJson(const std::string& json, AppSettings& outSettings);

}  // namespace edgedesktop
