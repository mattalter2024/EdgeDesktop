#pragma once

#include "core/settings.h"

#include <optional>
#include <string>
#include <vector>

namespace edgedesktop {

struct Point {
    int x = 0;
    int y = 0;

    bool operator==(const Point& other) const = default;
};

struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
    bool Contains(Point p) const {
        return p.x >= left && p.x < right && p.y >= top && p.y < bottom;
    }
    bool operator==(const Rect& other) const = default;
};

struct MonitorInfo {
    Rect bounds{};
    bool isPrimary = false;
    std::string id{};              // Stable device ID (e.g. "\\\\.\\DISPLAY1")
    std::string name{};            // Friendly label (e.g. "Dell U2723QE" or "Display 1")
    bool switchingEnabled = true;  // False when user disabled desktop switching on this monitor
};

enum class ScreenEdge {
    None = 0,
    Left = 1,
    Right = 2
};

struct EdgeHit {
    ScreenEdge edge = ScreenEdge::None;
    int monitorIndex = -1;
};

class MonitorGeometry {
public:
    void SetMonitors(std::vector<MonitorInfo> monitors);
    const std::vector<MonitorInfo>& GetMonitors() const { return monitors_; }

    // Updates each monitor's switchingEnabled flag from the list of disabled monitor IDs.
    void ApplyDisabledMonitors(const std::vector<std::string>& disabledIds);

    // Finds the monitor containing point p (or nearest monitor if cursor is clamped).
    int FindMonitorIndex(Point p) const;

    // Returns true if the monitor containing point p has desktop switching disabled.
    bool IsPointOnDisabledMonitor(Point p) const;

    // Detects if cursor p is on a true outer Left or Right edge (excluding disabled
    // monitors, internal shared monitor boundaries, and top/bottom corner dead zones).
    EdgeHit DetectOuterEdge(Point p,
                            int edgeThresholdPx,
                            int cornerDeadZonePx,
                            bool enableLeft,
                            bool enableRight) const;

    // Computes where to reposition the cursor after switching desktops, if applicable.
    std::optional<Point> ComputePostSwitchCursor(Point currentPos,
                                                 const EdgeHit& hit,
                                                 AfterSwitchBehavior behavior,
                                                 int edgeThresholdPx,
                                                 int bounceDistancePx) const;

    // Computes the screen-space rectangle for the visual edge dwell indicator.
    Rect ComputeOverlayRect(Point cursorPos,
                            const EdgeHit& hit,
                            int barWidthPx,
                            int barHeightPx) const;

private:
    bool HasAdjacentMonitorOnLeft(int monitorIdx, int y) const;
    bool HasAdjacentMonitorOnRight(int monitorIdx, int y) const;

    std::vector<MonitorInfo> monitors_;
};

}  // namespace edgedesktop
