#pragma once

#include "core/monitor_geometry.h"
#include "core/settings.h"

#include <cstdint>
#include <optional>

namespace edgedesktop {

enum class InputSource {
    Mouse = 0,
    Touchpad = 1
};

enum class SwitchDirection {
    None = 0,
    Previous = 1,  // Left virtual desktop (Win+Ctrl+Left)
    Next = 2       // Right virtual desktop (Win+Ctrl+Right)
};

struct PointerContext {
    Point cursorPos;
    bool mouseButtonDown = false;
    bool inFullscreenApp = false;
    bool inRemoteDesktop = false;
};

struct TouchpadFrame {
    int contactCount = 0;      // Active fingers on touchpad
    float avgNormX = 0.0f;     // Average normalized X [0.0 .. 1.0]
    float avgNormY = 0.0f;     // Average normalized Y [0.0 .. 1.0]
};

struct OverlayState {
    bool visible = false;
    ScreenEdge edge = ScreenEdge::None;
    Rect rect;
    float progress = 0.0f;     // 0.0 .. 1.0
    bool justSwitched = false; // Brief flash feedback right after switching
    InputSource source = InputSource::Mouse;
};

struct EngineAction {
    SwitchDirection switchDirection = SwitchDirection::None;
    std::optional<Point> warpCursorTo;
    OverlayState overlay;
    bool needsHighFreqTimer = false;
};

class EdgeSwitchEngine {
public:
    EdgeSwitchEngine();

    void SetSettings(const AppSettings& settings);
    const AppSettings& GetSettings() const { return settings_; }

    void SetMonitors(std::vector<MonitorInfo> monitors);
    const MonitorGeometry& GetGeometry() const { return geometry_; }

    // Notify engine of raw pointer delta (mouse or touchpad).
    void OnRawPointerDelta(int dx, int dy, InputSource source, uint64_t nowMs);

    // Notify engine of a Windows Precision Touchpad HID frame.
    // May immediately produce a swipe-triggered desktop switch action.
    EngineAction OnTouchpadFrame(const TouchpadFrame& frame,
                                 const PointerContext& ctx,
                                 uint64_t nowMs);

    // Periodic / pointer-move tick evaluating edge dwell and push-through.
    EngineAction OnPointerTick(const PointerContext& ctx, uint64_t nowMs);

    // Reset all transient state (e.g. on pause/resume or display change).
    void Reset();

    InputSource GetActiveInputSource(uint64_t nowMs) const;
    bool IsDwelling() const { return state_ == State::Dwelling; }

private:
    enum class State {
        Idle,
        Dwelling,
        WaitLeave,
        Cooldown
    };

    EngineAction TriggerEdgeSwitch(const PointerContext& ctx,
                                   const EdgeHit& hit,
                                   InputSource source,
                                   uint64_t nowMs);

    int EffectiveDwellMs(InputSource source) const;
    OverlayState BuildFlashOverlay(uint64_t nowMs) const;

    AppSettings settings_;
    MonitorGeometry geometry_;

    State state_ = State::Idle;
    EdgeHit activeHit_;
    uint64_t dwellStartMs_ = 0;
    uint64_t cooldownUntilMs_ = 0;

    // Input source tracking (with touchpad dominance window for synthetic mouse frames)
    InputSource lastSource_ = InputSource::Mouse;
    uint64_t lastTouchpadActivityMs_ = 0;

    // Touchpad edge push-through accumulator
    int edgePushAccumulator_ = 0;

    // Switch flash animation state
    uint64_t lastSwitchMs_ = 0;
    ScreenEdge lastSwitchEdge_ = ScreenEdge::None;
    Rect lastSwitchOverlayRect_;
    InputSource lastSwitchSource_ = InputSource::Mouse;

    // Multi-finger touchpad horizontal swipe recognizer state
    bool swipeTracking_ = false;
    bool swipeConsumed_ = false;
    int swipeFingerCount_ = 0;
    float swipeStartX_ = 0.0f;
    float swipeStartY_ = 0.0f;
    uint64_t swipeStartMs_ = 0;
};

}  // namespace edgedesktop
