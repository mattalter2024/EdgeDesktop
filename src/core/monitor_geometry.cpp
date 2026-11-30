#include "core/monitor_geometry.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace edgedesktop {

void MonitorGeometry::SetMonitors(std::vector<MonitorInfo> monitors) {
    monitors_ = std::move(monitors);
}

void MonitorGeometry::ApplyDisabledMonitors(const std::vector<std::string>& disabledIds) {
    for (auto& m : monitors_) {
        if (m.id.empty()) {
            m.switchingEnabled = true;
            continue;
        }
        bool disabled = std::find(disabledIds.begin(), disabledIds.end(), m.id) != disabledIds.end();
        m.switchingEnabled = !disabled;
    }
}

int MonitorGeometry::FindMonitorIndex(Point p) const {
    for (int i = 0; i < static_cast<int>(monitors_.size()); ++i) {
        if (monitors_[i].bounds.Contains(p)) {
            return i;
        }
    }
    // Fallback: closest monitor (e.g., if OS transiently reports cursor on exact right/bottom border)
    int bestIdx = -1;
    long long bestDistSq = std::numeric_limits<long long>::max();
    for (int i = 0; i < static_cast<int>(monitors_.size()); ++i) {
        const Rect& r = monitors_[i].bounds;
        int cx = std::max(r.left, std::min(p.x, r.right - 1));
        int cy = std::max(r.top, std::min(p.y, r.bottom - 1));
        long long dx = static_cast<long long>(p.x - cx);
        long long dy = static_cast<long long>(p.y - cy);
        long long distSq = dx * dx + dy * dy;
        if (distSq < bestDistSq) {
            bestDistSq = distSq;
            bestIdx = i;
        }
    }
    return bestIdx;
}

bool MonitorGeometry::IsPointOnDisabledMonitor(Point p) const {
    int idx = FindMonitorIndex(p);
    if (idx < 0) return false;
    return !monitors_[idx].switchingEnabled;
}

bool MonitorGeometry::HasAdjacentMonitorOnLeft(int monitorIdx, int y) const {
    const Rect& current = monitors_[monitorIdx].bounds;
    constexpr int kAdjacencyTolerancePx = 4;
    for (int i = 0; i < static_cast<int>(monitors_.size()); ++i) {
        if (i == monitorIdx) continue;
        const Rect& other = monitors_[i].bounds;
        if (y >= other.top && y < other.bottom) {
            if (other.right >= current.left - kAdjacencyTolerancePx &&
                other.right <= current.left + kAdjacencyTolerancePx) {
                return true;
            }
        }
    }
    return false;
}

bool MonitorGeometry::HasAdjacentMonitorOnRight(int monitorIdx, int y) const {
    const Rect& current = monitors_[monitorIdx].bounds;
    constexpr int kAdjacencyTolerancePx = 4;
    for (int i = 0; i < static_cast<int>(monitors_.size()); ++i) {
        if (i == monitorIdx) continue;
        const Rect& other = monitors_[i].bounds;
        if (y >= other.top && y < other.bottom) {
            if (other.left >= current.right - kAdjacencyTolerancePx &&
                other.left <= current.right + kAdjacencyTolerancePx) {
                return true;
            }
        }
    }
    return false;
}

EdgeHit MonitorGeometry::DetectOuterEdge(Point p,
                                         int edgeThresholdPx,
                                         int cornerDeadZonePx,
                                         bool enableLeft,
                                         bool enableRight) const {
    int idx = FindMonitorIndex(p);
    if (idx < 0 || !monitors_[idx].switchingEnabled) {
        return {};
    }
    const Rect& r = monitors_[idx].bounds;
    if (r.Width() <= 0 || r.Height() <= 0) {
        return {};
    }

    int effectiveDeadZone = std::max(0, std::min(cornerDeadZonePx, (r.Height() / 2) - 1));
    if (p.y < r.top + effectiveDeadZone || p.y >= r.bottom - effectiveDeadZone) {
        return {};
    }

    int threshold = std::max(1, edgeThresholdPx);
    // threshold=1 means exact outermost pixel (left or right-1)
    if (enableLeft && p.x <= r.left + (threshold - 1)) {
        if (!HasAdjacentMonitorOnLeft(idx, p.y)) {
            return {ScreenEdge::Left, idx};
        }
    }

    if (enableRight && p.x >= r.right - threshold) {
        if (!HasAdjacentMonitorOnRight(idx, p.y)) {
            return {ScreenEdge::Right, idx};
        }
    }

    return {};
}

std::optional<Point> MonitorGeometry::ComputePostSwitchCursor(
    Point currentPos,
    const EdgeHit& hit,
    AfterSwitchBehavior behavior,
    int edgeThresholdPx,
    int bounceDistancePx) const {
    if (hit.edge == ScreenEdge::None || hit.monitorIndex < 0 ||
        hit.monitorIndex >= static_cast<int>(monitors_.size())) {
        return std::nullopt;
    }

    if (behavior == AfterSwitchBehavior::StayRequireLeave) {
        return std::nullopt;
    }

    int safeInset = std::max(edgeThresholdPx + 4, bounceDistancePx);

    if (behavior == AfterSwitchBehavior::BounceBack) {
        const Rect& r = monitors_[hit.monitorIndex].bounds;
        int clampedY = std::max(r.top, std::min(currentPos.y, r.bottom - 1));
        if (hit.edge == ScreenEdge::Left) {
            int newX = std::min(r.right - 1, r.left + safeInset);
            return Point{newX, clampedY};
        } else {
            int newX = std::max(r.left, r.right - 1 - safeInset);
            return Point{newX, clampedY};
        }
    }

    // WrapOpposite: find the outermost ENABLED monitor on the opposite side covering currentPos.y
    // (or the overall outermost enabled monitor on the opposite side if none directly covers y).
    int targetIdx = hit.monitorIndex;
    bool foundCoveringY = false;

    for (int i = 0; i < static_cast<int>(monitors_.size()); ++i) {
        if (!monitors_[i].switchingEnabled) continue;
        const Rect& r = monitors_[i].bounds;
        bool coversY = (currentPos.y >= r.top && currentPos.y < r.bottom);
        if (hit.edge == ScreenEdge::Right) {
            // Wrap to leftmost outer edge
            if (coversY) {
                if (!foundCoveringY || r.left < monitors_[targetIdx].bounds.left) {
                    targetIdx = i;
                    foundCoveringY = true;
                }
            } else if (!foundCoveringY && r.left < monitors_[targetIdx].bounds.left) {
                targetIdx = i;
            }
        } else {
            // Wrap to rightmost outer edge
            if (coversY) {
                if (!foundCoveringY || r.right > monitors_[targetIdx].bounds.right) {
                    targetIdx = i;
                    foundCoveringY = true;
                }
            } else if (!foundCoveringY && r.right > monitors_[targetIdx].bounds.right) {
                targetIdx = i;
            }
        }
    }

    const Rect& targetRect = monitors_[targetIdx].bounds;
    int clampedY = std::max(targetRect.top, std::min(currentPos.y, targetRect.bottom - 1));
    if (hit.edge == ScreenEdge::Right) {
        int newX = std::min(targetRect.right - 1, targetRect.left + safeInset);
        return Point{newX, clampedY};
    } else {
        int newX = std::max(targetRect.left, targetRect.right - 1 - safeInset);
        return Point{newX, clampedY};
    }
}

Rect MonitorGeometry::ComputeOverlayRect(Point cursorPos,
                                         const EdgeHit& hit,
                                         int barWidthPx,
                                         int barHeightPx) const {
    if (hit.edge == ScreenEdge::None || hit.monitorIndex < 0 ||
        hit.monitorIndex >= static_cast<int>(monitors_.size())) {
        return {};
    }
    const Rect& r = monitors_[hit.monitorIndex].bounds;
    int w = std::max(4, barWidthPx);
    int h = std::max(24, std::min(barHeightPx, std::max(24, r.Height() - 32)));

    int top = cursorPos.y - h / 2;
    top = std::max(r.top + 16, std::min(top, r.bottom - 16 - h));

    if (hit.edge == ScreenEdge::Left) {
        return Rect{r.left, top, r.left + w, top + h};
    }
    return Rect{r.right - w, top, r.right, top + h};
}

}  // namespace edgedesktop
