#include "core/edge_switch_engine.h"
#include "core/monitor_geometry.h"
#include "core/settings.h"

#include <cmath>
#include <iostream>
#include <string>

namespace {

int gTestsRun = 0;
int gTestsFailed = 0;

#define CHECK(expr)                                                               \
    do {                                                                          \
        ++gTestsRun;                                                              \
        if (!(expr)) {                                                            \
            ++gTestsFailed;                                                       \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #expr   \
                      << "\n";                                                    \
        }                                                                         \
    } while (0)

using namespace edgedesktop;

void TestSettingsJsonRoundTripAndClamping() {
    AppSettings s;
    s.enabled = false;
    s.mouseDwellMs = 625;
    s.edgeThresholdPx = 5;
    s.cornerDeadZonePx = 110;
    s.enableLeftEdge = true;
    s.enableRightEdge = false;
    s.cooldownMs = 750;
    s.afterSwitch = AfterSwitchBehavior::WrapOpposite;
    s.bounceDistancePx = 36;
    s.pauseWhenMouseButtonDown = false;
    s.pauseInFullscreenApps = true;
    s.showEdgeIndicator = false;
    s.touchpadEnabled = true;
    s.useSeparateTouchpadDwell = true;
    s.touchpadDwellMs = 175;
    s.touchpadEdgePushEnabled = true;
    s.touchpadPushThreshold = 60;
    s.touchpadSwipeGestureEnabled = true;
    s.touchpadSwipeFingers = 4;
    s.invertTouchpadDirection = true;
    s.startWithWindows = true;
    s.startMinimizedToTray = false;

    std::string json = SerializeSettingsJson(s);
    AppSettings parsed;
    CHECK(DeserializeSettingsJson(json, parsed));
    CHECK(parsed == s);

    // Out-of-range values should clamp cleanly
    AppSettings bad;
    CHECK(DeserializeSettingsJson(
        R"({"mouseDwellMs": 5, "touchpadDwellMs": 99999, "touchpadSwipeFingers": 7, "unknownKey": {"nested": [1,2]}})",
        bad));
    CHECK(bad.mouseDwellMs == 50);
    CHECK(bad.touchpadDwellMs == 3000);
    CHECK(bad.touchpadSwipeFingers == 3);

    // Malformed JSON should return false
    AppSettings ignored;
    CHECK(!DeserializeSettingsJson("not json", ignored));
}

void TestMultiMonitorOuterEdgesAndDeadZone() {
    MonitorGeometry geom;
    // Two side-by-side 1920x1080 monitors: Left [-1920..0), Primary [0..1920)
    geom.SetMonitors({
        MonitorInfo{Rect{-1920, 0, 0, 1080}, false},
        MonitorInfo{Rect{0, 0, 1920, 1080}, true},
    });

    // Shared internal boundary between monitors (x = -1 and x = 0) must NOT trigger!
    auto internalLeft = geom.DetectOuterEdge(Point{-1, 500}, 2, 80, true, true);
    CHECK(internalLeft.edge == ScreenEdge::None);

    auto internalRight = geom.DetectOuterEdge(Point{0, 500}, 2, 80, true, true);
    CHECK(internalRight.edge == ScreenEdge::None);

    // True outer left edge (x = -1920) triggers Left
    auto outerLeft = geom.DetectOuterEdge(Point{-1920, 500}, 2, 80, true, true);
    CHECK(outerLeft.edge == ScreenEdge::Left);
    CHECK(outerLeft.monitorIndex == 0);

    // True outer right edge (x = 1919) triggers Right
    auto outerRight = geom.DetectOuterEdge(Point{1919, 500}, 2, 80, true, true);
    CHECK(outerRight.edge == ScreenEdge::Right);
    CHECK(outerRight.monitorIndex == 1);

    // Top-right corner (Close button) inside 80px corner dead zone must NOT trigger
    auto topRightCorner = geom.DetectOuterEdge(Point{1919, 15}, 2, 80, true, true);
    CHECK(topRightCorner.edge == ScreenEdge::None);

    // Bottom-left corner (Start button) inside 80px corner dead zone must NOT trigger
    auto bottomLeftCorner = geom.DetectOuterEdge(Point{-1920, 1050}, 2, 80, true, true);
    CHECK(bottomLeftCorner.edge == ScreenEdge::None);

    // WrapOpposite from outer right edge wraps to outer left edge of left monitor
    auto wrapped = geom.ComputePostSwitchCursor(
        Point{1919, 500}, outerRight, AfterSwitchBehavior::WrapOpposite, 2, 24);
    CHECK(wrapped.has_value());
    CHECK(wrapped->x == -1920 + 24);
    CHECK(wrapped->y == 500);
}

void TestMouseDwellTimingAndBounceBack() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({MonitorInfo{Rect{0, 0, 1920, 1080}, true}});

    AppSettings s;
    s.mouseDwellMs = 400;
    s.cooldownMs = 500;
    s.afterSwitch = AfterSwitchBehavior::BounceBack;
    s.bounceDistancePx = 24;
    engine.SetSettings(s);

    PointerContext ctx{Point{1919, 500}, false, false};

    // Start dwelling at t=1000
    auto a0 = engine.OnPointerTick(ctx, 1000);
    CHECK(a0.switchDirection == SwitchDirection::None);
    CHECK(a0.overlay.visible);
    CHECK(std::fabs(a0.overlay.progress - 0.0f) < 0.01f);

    // Halfway at t=1200 -> 50% progress, no switch yet
    auto a1 = engine.OnPointerTick(ctx, 1200);
    CHECK(a1.switchDirection == SwitchDirection::None);
    CHECK(a1.overlay.visible);
    CHECK(std::fabs(a1.overlay.progress - 0.5f) < 0.02f);

    // Dwell completed at t=1400 -> switches Next and bounces cursor inward
    auto a2 = engine.OnPointerTick(ctx, 1400);
    CHECK(a2.switchDirection == SwitchDirection::Next);
    CHECK(a2.warpCursorTo.has_value());
    CHECK(a2.warpCursorTo->x == 1919 - 24);

    // During cooldown (t=1600), staying on edge must NOT re-trigger
    auto a3 = engine.OnPointerTick(ctx, 1600);
    CHECK(a3.switchDirection == SwitchDirection::None);
}

void TestStayRequireLeaveBehavior() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({MonitorInfo{Rect{0, 0, 1920, 1080}, true}});

    AppSettings s;
    s.mouseDwellMs = 200;
    s.cooldownMs = 100;
    s.afterSwitch = AfterSwitchBehavior::StayRequireLeave;
    engine.SetSettings(s);

    PointerContext onLeft{Point{0, 500}, false, false};
    engine.OnPointerTick(onLeft, 1000);
    auto trig = engine.OnPointerTick(onLeft, 1200);
    CHECK(trig.switchDirection == SwitchDirection::Previous);
    CHECK(!trig.warpCursorTo.has_value());

    // Remaining on the edge even long after cooldown must NOT trigger again
    auto still = engine.OnPointerTick(onLeft, 3000);
    CHECK(still.switchDirection == SwitchDirection::None);

    // Moving away from the edge re-arms
    PointerContext away{Point{50, 500}, false, false};
    engine.OnPointerTick(away, 3050);

    // Returning to edge triggers again after dwell
    engine.OnPointerTick(onLeft, 3100);
    auto trig2 = engine.OnPointerTick(onLeft, 3300);
    CHECK(trig2.switchDirection == SwitchDirection::Previous);
}

void TestTouchpadSeparateDwellAndEdgePushThrough() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({MonitorInfo{Rect{0, 0, 1920, 1080}, true}});

    AppSettings s;
    s.mouseDwellMs = 800;
    s.useSeparateTouchpadDwell = true;
    s.touchpadDwellMs = 200;
    s.touchpadEdgePushEnabled = true;
    s.touchpadPushThreshold = 40;
    engine.SetSettings(s);

    PointerContext onRight{Point{1919, 500}, false, false};

    // Touchpad activity switches active input source to Touchpad
    engine.OnTouchpadFrame(TouchpadFrame{1, 0.8f, 0.5f}, onRight, 1000);
    CHECK(engine.GetActiveInputSource(1050) == InputSource::Touchpad);

    // Start dwelling at t=1000; synthetic mouse event from touchpad at t=1050 stays classified as Touchpad
    engine.OnPointerTick(onRight, 1000);
    engine.OnRawPointerDelta(15, 0, InputSource::Mouse, 1050);
    CHECK(engine.GetActiveInputSource(1050) == InputSource::Touchpad);

    // Push past right edge by 25 more units -> total 40 >= threshold 40 triggers IMMEDIATELY at t=1060 (< 200ms!)
    engine.OnRawPointerDelta(25, 0, InputSource::Touchpad, 1060);
    auto pushAction = engine.OnPointerTick(onRight, 1060);
    CHECK(pushAction.switchDirection == SwitchDirection::Next);
}

void TestPrecisionTouchpadThreeFingerSwipe() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({MonitorInfo{Rect{0, 0, 1920, 1080}, true}});

    AppSettings s;
    s.touchpadEnabled = true;
    s.touchpadSwipeGestureEnabled = true;
    s.touchpadSwipeFingers = 3;
    s.invertTouchpadDirection = false;
    s.cooldownMs = 400;
    engine.SetSettings(s);

    PointerContext mid{Point{960, 540}, false, false};

    // Anchor 3 fingers at x=0.30, y=0.50
    auto f0 = engine.OnTouchpadFrame(TouchpadFrame{3, 0.30f, 0.50f}, mid, 1000);
    CHECK(f0.switchDirection == SwitchDirection::None);

    // Vertical 3-finger movement should NOT trigger desktop switch
    auto fVert = engine.OnTouchpadFrame(TouchpadFrame{3, 0.32f, 0.72f}, mid, 1060);
    CHECK(fVert.switchDirection == SwitchDirection::None);

    // Lift fingers, then clean horizontal swipe right
    engine.OnTouchpadFrame(TouchpadFrame{0, 0.0f, 0.0f}, mid, 1100);
    engine.OnTouchpadFrame(TouchpadFrame{3, 0.30f, 0.50f}, mid, 1200);
    auto fSwipe = engine.OnTouchpadFrame(TouchpadFrame{3, 0.48f, 0.51f}, mid, 1280);
    CHECK(fSwipe.switchDirection == SwitchDirection::Next);

    // Continuing same gesture without lifting must NOT double-trigger
    auto fHold = engine.OnTouchpadFrame(TouchpadFrame{3, 0.70f, 0.51f}, mid, 1800);
    CHECK(fHold.switchDirection == SwitchDirection::None);

    // Lift and test inverted direction
    engine.OnTouchpadFrame(TouchpadFrame{0, 0.0f, 0.0f}, mid, 1900);
    s.invertTouchpadDirection = true;
    engine.SetSettings(s);
    engine.OnTouchpadFrame(TouchpadFrame{3, 0.30f, 0.50f}, mid, 2400);
    auto fInv = engine.OnTouchpadFrame(TouchpadFrame{3, 0.50f, 0.50f}, mid, 2480);
    CHECK(fInv.switchDirection == SwitchDirection::Previous);
}

void TestGuardsMouseButtonAndFullscreen() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({MonitorInfo{Rect{0, 0, 1920, 1080}, true}});

    AppSettings s;
    s.mouseDwellMs = 150;
    s.pauseWhenMouseButtonDown = true;
    s.pauseInFullscreenApps = true;
    engine.SetSettings(s);

    // Holding mouse button (dragging window for Windows 11 Snap Assist) cancels dwell
    PointerContext dragging{Point{0, 500}, true, false};
    engine.OnPointerTick(dragging, 1000);
    auto aDrag = engine.OnPointerTick(dragging, 1500);
    CHECK(aDrag.switchDirection == SwitchDirection::None);

    // Fullscreen app cancels dwell and swipe
    PointerContext fs{Point{1919, 500}, false, true, false};
    engine.OnPointerTick(fs, 2000);
    auto aFs = engine.OnPointerTick(fs, 2500);
    CHECK(aFs.switchDirection == SwitchDirection::None);
}

void TestDisabledMonitorsAndWrap() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({
        MonitorInfo{Rect{0, 0, 1920, 1080}, true, R"(\\.\DISPLAY1)", "Display 1", true},
        MonitorInfo{Rect{1920, 0, 3840, 1080}, false, R"(\\.\DISPLAY2)", "Display 2", true},
    });

    AppSettings s;
    s.mouseDwellMs = 200;
    s.cooldownMs = 200;
    s.afterSwitch = AfterSwitchBehavior::WrapOpposite;
    s.bounceDistancePx = 24;
    s.SetMonitorDisabled(R"(\\.\DISPLAY2)", true);
    s.touchpadEnabled = true;
    s.touchpadSwipeGestureEnabled = true;
    s.touchpadSwipeFingers = 3;
    engine.SetSettings(s);

    // JSON round-trip with backslashes in Windows monitor device IDs
    std::string json = SerializeSettingsJson(s);
    AppSettings parsed;
    CHECK(DeserializeSettingsJson(json, parsed));
    CHECK(parsed.IsMonitorDisabled(R"(\\.\DISPLAY2)"));
    CHECK(!parsed.IsMonitorDisabled(R"(\\.\DISPLAY1)"));

    // Outer right edge of disabled Display 2 must NOT trigger switching
    PointerContext onDisabledRight{Point{3839, 500}, false, false, false};
    engine.OnPointerTick(onDisabledRight, 1000);
    auto aDisabled = engine.OnPointerTick(onDisabledRight, 1400);
    CHECK(aDisabled.switchDirection == SwitchDirection::None);
    CHECK(!aDisabled.overlay.visible);

    // 3-finger touchpad swipe while cursor is on disabled Display 2 must NOT trigger
    PointerContext midDisabled{Point{2500, 500}, false, false, false};
    engine.OnTouchpadFrame(TouchpadFrame{3, 0.30f, 0.50f}, midDisabled, 1500);
    auto swDisabled = engine.OnTouchpadFrame(TouchpadFrame{3, 0.55f, 0.50f}, midDisabled, 1560);
    CHECK(swDisabled.switchDirection == SwitchDirection::None);
    engine.OnTouchpadFrame(TouchpadFrame{0, 0.0f, 0.0f}, midDisabled, 1600);

    // Shared internal boundary on Display 1 right edge (x=1919) STILL must NOT trigger
    PointerContext sharedEdge{Point{1919, 500}, false, false, false};
    engine.OnPointerTick(sharedEdge, 1700);
    auto aShared = engine.OnPointerTick(sharedEdge, 2100);
    CHECK(aShared.switchDirection == SwitchDirection::None);

    // Outer left edge of enabled Display 1 MUST trigger, and WrapOpposite stays on enabled Display 1
    engine.OnRawPointerDelta(-10, 0, InputSource::Mouse, 2190);
    PointerContext onEnabledLeft{Point{0, 500}, false, false, false};
    engine.OnPointerTick(onEnabledLeft, 2200);
    auto aEnabled = engine.OnPointerTick(onEnabledLeft, 2400);
    CHECK(aEnabled.switchDirection == SwitchDirection::Previous);
    CHECK(aEnabled.warpCursorTo.has_value());
    CHECK(aEnabled.warpCursorTo->x == 1919 - 24);
}

void TestRemoteDesktopFullscreenBypass() {
    EdgeSwitchEngine engine;
    engine.SetMonitors({MonitorInfo{Rect{0, 0, 1920, 1080}, true, R"(\\.\DISPLAY1)", "Display 1", true}});

    AppSettings s;
    s.mouseDwellMs = 150;
    s.pauseInFullscreenApps = true;
    s.allowSwitchOverRemoteDesktop = true;
    s.touchpadEnabled = true;
    s.touchpadSwipeGestureEnabled = true;
    s.touchpadSwipeFingers = 3;
    engine.SetSettings(s);

    // Fullscreen Remote Desktop MUST allow edge dwell switching when allowSwitchOverRemoteDesktop=true
    PointerContext rdpFs{Point{1919, 500}, false, true, true};
    engine.OnPointerTick(rdpFs, 1000);
    auto aRdp = engine.OnPointerTick(rdpFs, 1150);
    CHECK(aRdp.switchDirection == SwitchDirection::Next);

    // Fullscreen Remote Desktop MUST also allow touchpad swipe when allowSwitchOverRemoteDesktop=true
    PointerContext rdpMid{Point{960, 540}, false, true, true};
    engine.OnTouchpadFrame(TouchpadFrame{3, 0.30f, 0.50f}, rdpMid, 2000);
    auto swRdp = engine.OnTouchpadFrame(TouchpadFrame{3, 0.52f, 0.50f}, rdpMid, 2060);
    CHECK(swRdp.switchDirection == SwitchDirection::Next);
    engine.OnTouchpadFrame(TouchpadFrame{0, 0.0f, 0.0f}, rdpMid, 2100);

    // Turning allowSwitchOverRemoteDesktop OFF causes fullscreen RDP to be blocked by fullscreen guard
    s.allowSwitchOverRemoteDesktop = false;
    engine.SetSettings(s);
    engine.OnPointerTick(rdpFs, 3000);
    auto aRdpBlocked = engine.OnPointerTick(rdpFs, 3500);
    CHECK(aRdpBlocked.switchDirection == SwitchDirection::None);
}

}  // namespace

int main() {
    TestSettingsJsonRoundTripAndClamping();
    TestMultiMonitorOuterEdgesAndDeadZone();
    TestMouseDwellTimingAndBounceBack();
    TestStayRequireLeaveBehavior();
    TestTouchpadSeparateDwellAndEdgePushThrough();
    TestPrecisionTouchpadThreeFingerSwipe();
    TestGuardsMouseButtonAndFullscreen();
    TestDisabledMonitorsAndWrap();
    TestRemoteDesktopFullscreenBypass();

    std::cout << "EdgeDesktop core tests: " << (gTestsRun - gTestsFailed)
              << "/" << gTestsRun << " passed.\n";
    return gTestsFailed == 0 ? 0 : 1;
}
