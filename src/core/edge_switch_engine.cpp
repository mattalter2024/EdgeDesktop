#include "core/edge_switch_engine.h"

#include <algorithm>
#include <cmath>

namespace edgedesktop {

namespace {

constexpr uint64_t kTouchpadDominanceWindowMs = 200;
constexpr uint64_t kSwitchFlashDurationMs = 240;
constexpr int kOverlayBarWidthPx = 8;
constexpr int kOverlayBarHeightPx = 156;
constexpr int kLeaveHysteresisExtraPx = 8;
constexpr float kSwipeHorizontalThreshold = 0.14f;
constexpr float kSwipeDirectionRatio = 1.7f;
constexpr uint64_t kSwipeMaxDurationMs = 750;

}  // namespace

EdgeSwitchEngine::EdgeSwitchEngine() {
    settings_.Clamp();
}

void EdgeSwitchEngine::SetSettings(const AppSettings& settings) {
    settings_ = settings;
    settings_.Clamp();
    geometry_.ApplyDisabledMonitors(settings_.disabledMonitorIds);
    if (!settings_.enabled) {
        Reset();
    }
}

void EdgeSwitchEngine::SetMonitors(std::vector<MonitorInfo> monitors) {
    geometry_.SetMonitors(std::move(monitors));
    geometry_.ApplyDisabledMonitors(settings_.disabledMonitorIds);
    Reset();
}

void EdgeSwitchEngine::Reset() {
    state_ = State::Idle;
    activeHit_ = {};
    dwellStartMs_ = 0;
    cooldownUntilMs_ = 0;
    edgePushAccumulator_ = 0;
    swipeTracking_ = false;
    swipeConsumed_ = false;
    swipeFingerCount_ = 0;
}

InputSource EdgeSwitchEngine::GetActiveInputSource(uint64_t nowMs) const {
    if (lastTouchpadActivityMs_ > 0 && nowMs >= lastTouchpadActivityMs_ &&
        (nowMs - lastTouchpadActivityMs_) <= kTouchpadDominanceWindowMs) {
        return InputSource::Touchpad;
    }
    return lastSource_;
}

int EdgeSwitchEngine::EffectiveDwellMs(InputSource source) const {
    if (source == InputSource::Touchpad && settings_.useSeparateTouchpadDwell) {
        return settings_.touchpadDwellMs;
    }
    return settings_.mouseDwellMs;
}

OverlayState EdgeSwitchEngine::BuildFlashOverlay(uint64_t nowMs) const {
    OverlayState ov;
    if (!settings_.showEdgeIndicator || lastSwitchMs_ == 0 ||
        lastSwitchEdge_ == ScreenEdge::None || nowMs < lastSwitchMs_) {
        return ov;
    }
    uint64_t elapsed = nowMs - lastSwitchMs_;
    if (elapsed < kSwitchFlashDurationMs) {
        ov.visible = true;
        ov.edge = lastSwitchEdge_;
        ov.rect = lastSwitchOverlayRect_;
        ov.progress = 1.0f - (static_cast<float>(elapsed) / static_cast<float>(kSwitchFlashDurationMs));
        ov.justSwitched = true;
        ov.source = lastSwitchSource_;
    }
    return ov;
}

void EdgeSwitchEngine::OnRawPointerDelta(int dx, int dy, InputSource source, uint64_t nowMs) {
    (void)dy;
    if (source == InputSource::Touchpad) {
        lastTouchpadActivityMs_ = nowMs;
        lastSource_ = InputSource::Touchpad;
    } else {
        // Ignore synthetic mouse events emitted immediately alongside Precision Touchpad HID frames
        if (lastTouchpadActivityMs_ == 0 || nowMs < lastTouchpadActivityMs_ ||
            (nowMs - lastTouchpadActivityMs_) > kTouchpadDominanceWindowMs) {
            lastSource_ = InputSource::Mouse;
        }
    }

    // Track overscroll edge push while dwelling on an outer edge with touchpad
    if (state_ == State::Dwelling && activeHit_.edge != ScreenEdge::None &&
        GetActiveInputSource(nowMs) == InputSource::Touchpad &&
        settings_.touchpadEnabled && settings_.touchpadEdgePushEnabled) {
        if (activeHit_.edge == ScreenEdge::Left) {
            if (dx < 0) {
                edgePushAccumulator_ += (-dx);
            } else if (dx > 2) {
                edgePushAccumulator_ = 0;
            }
        } else if (activeHit_.edge == ScreenEdge::Right) {
            if (dx > 0) {
                edgePushAccumulator_ += dx;
            } else if (dx < -2) {
                edgePushAccumulator_ = 0;
            }
        }
    }
}

EngineAction EdgeSwitchEngine::OnTouchpadFrame(const TouchpadFrame& frame,
                                               const PointerContext& ctx,
                                               uint64_t nowMs) {
    EngineAction action;
    if (frame.contactCount > 0) {
        lastTouchpadActivityMs_ = nowMs;
        lastSource_ = InputSource::Touchpad;
    }

    if (!settings_.enabled || !settings_.touchpadEnabled) {
        swipeTracking_ = false;
        swipeConsumed_ = false;
        return action;
    }

    // Do not switch desktops when cursor is on a monitor disabled by the user
    if (geometry_.IsPointOnDisabledMonitor(ctx.cursorPos)) {
        swipeTracking_ = false;
        swipeConsumed_ = false;
        return action;
    }

    bool blockedByFullscreen = ctx.inFullscreenApp && settings_.pauseInFullscreenApps &&
                               !(ctx.inRemoteDesktop && settings_.allowSwitchOverRemoteDesktop);
    if (blockedByFullscreen) {
        swipeTracking_ = false;
        swipeConsumed_ = false;
        return action;
    }

    if (!settings_.touchpadSwipeGestureEnabled) {
        swipeTracking_ = false;
        swipeConsumed_ = false;
        return action;
    }

    if (frame.contactCount == 0) {
        swipeTracking_ = false;
        swipeConsumed_ = false;
        swipeFingerCount_ = 0;
        return action;
    }

    if (frame.contactCount != settings_.touchpadSwipeFingers) {
        // Finger count changed (e.g. placing fingers down sequentially); re-anchor if not consumed
        if (!swipeConsumed_) {
            swipeTracking_ = false;
            swipeFingerCount_ = frame.contactCount;
        }
        return action;
    }

    if (swipeConsumed_) {
        return action;
    }

    if (!swipeTracking_ || swipeFingerCount_ != frame.contactCount) {
        swipeTracking_ = true;
        swipeFingerCount_ = frame.contactCount;
        swipeStartX_ = frame.avgNormX;
        swipeStartY_ = frame.avgNormY;
        swipeStartMs_ = nowMs;
        return action;
    }

    // Check cooldown
    if (nowMs < cooldownUntilMs_) {
        return action;
    }

    if (nowMs >= swipeStartMs_ && (nowMs - swipeStartMs_) > kSwipeMaxDurationMs) {
        // Re-anchor slow touches so resting fingers don't trigger a stale swipe
        swipeStartX_ = frame.avgNormX;
        swipeStartY_ = frame.avgNormY;
        swipeStartMs_ = nowMs;
        return action;
    }

    float dx = frame.avgNormX - swipeStartX_;
    float dy = frame.avgNormY - swipeStartY_;
    float absDx = std::fabs(dx);
    float absDy = std::fabs(dy);

    if (absDx >= kSwipeHorizontalThreshold && absDx >= absDy * kSwipeDirectionRatio) {
        // Default: swiping right switches to Next desktop (or Previous if inverted/natural)
        bool swipeRight = (dx > 0.0f);
        if (settings_.invertTouchpadDirection) {
            swipeRight = !swipeRight;
        }
        action.switchDirection = swipeRight ? SwitchDirection::Next : SwitchDirection::Previous;
        swipeConsumed_ = true;
        cooldownUntilMs_ = nowMs + static_cast<uint64_t>(settings_.cooldownMs);
        state_ = State::Cooldown;
        activeHit_ = {};
        edgePushAccumulator_ = 0;

        // Show subtle edge flash on the side we switched toward
        ScreenEdge flashEdge = (action.switchDirection == SwitchDirection::Next)
                                   ? ScreenEdge::Right
                                   : ScreenEdge::Left;
        int monIdx = geometry_.FindMonitorIndex(ctx.cursorPos);
        if (monIdx >= 0) {
            EdgeHit fakeHit{flashEdge, monIdx};
            lastSwitchMs_ = nowMs;
            lastSwitchEdge_ = flashEdge;
            lastSwitchOverlayRect_ =
                geometry_.ComputeOverlayRect(ctx.cursorPos, fakeHit, kOverlayBarWidthPx, kOverlayBarHeightPx);
            lastSwitchSource_ = InputSource::Touchpad;
            action.overlay = BuildFlashOverlay(nowMs);
            action.needsHighFreqTimer = action.overlay.visible;
        }
    }

    return action;
}

EngineAction EdgeSwitchEngine::TriggerEdgeSwitch(const PointerContext& ctx,
                                                 const EdgeHit& hit,
                                                 InputSource source,
                                                 uint64_t nowMs) {
    EngineAction action;
    action.switchDirection =
        (hit.edge == ScreenEdge::Left) ? SwitchDirection::Previous : SwitchDirection::Next;

    action.warpCursorTo = geometry_.ComputePostSwitchCursor(
        ctx.cursorPos, hit, settings_.afterSwitch, settings_.edgeThresholdPx, settings_.bounceDistancePx);

    lastSwitchMs_ = nowMs;
    lastSwitchEdge_ = hit.edge;
    lastSwitchOverlayRect_ =
        geometry_.ComputeOverlayRect(ctx.cursorPos, hit, kOverlayBarWidthPx, kOverlayBarHeightPx);
    lastSwitchSource_ = source;

    cooldownUntilMs_ = nowMs + static_cast<uint64_t>(settings_.cooldownMs);
    edgePushAccumulator_ = 0;

    if (settings_.afterSwitch == AfterSwitchBehavior::StayRequireLeave) {
        state_ = State::WaitLeave;
        activeHit_ = hit;
    } else {
        state_ = State::Cooldown;
        activeHit_ = {};
    }

    action.overlay = BuildFlashOverlay(nowMs);
    action.needsHighFreqTimer = true;
    return action;
}

EngineAction EdgeSwitchEngine::OnPointerTick(const PointerContext& ctx, uint64_t nowMs) {
    EngineAction action;

    if (!settings_.enabled) {
        Reset();
        return action;
    }

    // Guard: pause while mouse button is pressed (preserves Windows 11 Snap Assist & drag-and-drop)
    if (ctx.mouseButtonDown && settings_.pauseWhenMouseButtonDown) {
        if (state_ == State::Dwelling) {
            state_ = State::Idle;
            activeHit_ = {};
            edgePushAccumulator_ = 0;
        }
        return action;
    }

    // Guard: pause in fullscreen apps & games (unless foreground is Remote Desktop and bypass is enabled)
    bool blockedByFullscreen = ctx.inFullscreenApp && settings_.pauseInFullscreenApps &&
                               !(ctx.inRemoteDesktop && settings_.allowSwitchOverRemoteDesktop);
    if (blockedByFullscreen) {
        if (state_ == State::Dwelling) {
            state_ = State::Idle;
            activeHit_ = {};
            edgePushAccumulator_ = 0;
        }
        return action;
    }

    InputSource source = GetActiveInputSource(nowMs);

    // If user disabled touchpad edge switching and active input is touchpad, do not dwell
    if (source == InputSource::Touchpad && !settings_.touchpadEnabled) {
        if (state_ == State::Dwelling) {
            state_ = State::Idle;
            activeHit_ = {};
            edgePushAccumulator_ = 0;
        }
        return action;
    }

    // Handle Cooldown state
    if (state_ == State::Cooldown) {
        action.overlay = BuildFlashOverlay(nowMs);
        if (nowMs < cooldownUntilMs_) {
            action.needsHighFreqTimer = action.overlay.visible;
            return action;
        }
        state_ = State::Idle;
    }

    // Handle WaitLeave state (StayRequireLeave mode)
    if (state_ == State::WaitLeave) {
        action.overlay = BuildFlashOverlay(nowMs);
        int leaveZone = settings_.edgeThresholdPx + kLeaveHysteresisExtraPx;
        EdgeHit stillOnEdge = geometry_.DetectOuterEdge(
            ctx.cursorPos, leaveZone, 0, settings_.enableLeftEdge, settings_.enableRightEdge);
        if (stillOnEdge.edge == activeHit_.edge && stillOnEdge.monitorIndex == activeHit_.monitorIndex) {
            action.needsHighFreqTimer = action.overlay.visible;
            return action;
        }
        // Cursor moved cleanly away from the edge
        state_ = State::Idle;
        activeHit_ = {};
    }

    // Check current outer edge hit
    EdgeHit hit = geometry_.DetectOuterEdge(
        ctx.cursorPos,
        settings_.edgeThresholdPx,
        settings_.cornerDeadZonePx,
        settings_.enableLeftEdge,
        settings_.enableRightEdge);

    if (hit.edge == ScreenEdge::None) {
        state_ = State::Idle;
        activeHit_ = {};
        edgePushAccumulator_ = 0;
        action.overlay = BuildFlashOverlay(nowMs);
        action.needsHighFreqTimer = action.overlay.visible;
        return action;
    }

    // Respect cooldown even when entering a new edge right after a swipe/switch
    if (nowMs < cooldownUntilMs_) {
        action.overlay = BuildFlashOverlay(nowMs);
        action.needsHighFreqTimer = true;
        return action;
    }

    // Start dwelling or continue dwelling
    if (state_ != State::Dwelling || hit.edge != activeHit_.edge ||
        hit.monitorIndex != activeHit_.monitorIndex) {
        state_ = State::Dwelling;
        activeHit_ = hit;
        dwellStartMs_ = nowMs;
        edgePushAccumulator_ = 0;
    }

    int targetDwellMs = EffectiveDwellMs(source);
    uint64_t elapsedMs = (nowMs >= dwellStartMs_) ? (nowMs - dwellStartMs_) : 0;
    float timeProgress =
        (targetDwellMs > 0)
            ? std::min(1.0f, static_cast<float>(elapsedMs) / static_cast<float>(targetDwellMs))
            : 1.0f;

    float pushProgress = 0.0f;
    if (source == InputSource::Touchpad && settings_.touchpadEdgePushEnabled &&
        settings_.touchpadPushThreshold > 0) {
        pushProgress = std::min(1.0f,
                                static_cast<float>(edgePushAccumulator_) /
                                    static_cast<float>(settings_.touchpadPushThreshold));
    }

    float combinedProgress = std::max(timeProgress, pushProgress);

    if (combinedProgress >= 1.0f) {
        return TriggerEdgeSwitch(ctx, hit, source, nowMs);
    }

    if (settings_.showEdgeIndicator) {
        action.overlay.visible = true;
        action.overlay.edge = hit.edge;
        action.overlay.rect =
            geometry_.ComputeOverlayRect(ctx.cursorPos, hit, kOverlayBarWidthPx, kOverlayBarHeightPx);
        action.overlay.progress = combinedProgress;
        action.overlay.justSwitched = false;
        action.overlay.source = source;
    }
    action.needsHighFreqTimer = true;
    return action;
}

}  // namespace edgedesktop
