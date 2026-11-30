#include "core/settings.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_map>

namespace edgedesktop {

namespace {

int ClampInt(int v, int lo, int hi) {
    return std::max(lo, std::min(v, hi));
}

void SkipWhitespace(const std::string& s, size_t& pos) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
}

bool ParseJsonString(const std::string& s, size_t& pos, std::string& out) {
    SkipWhitespace(s, pos);
    if (pos >= s.size() || s[pos] != '"') {
        return false;
    }
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') {
            return true;
        }
        if (c == '\\') {
            if (pos >= s.size()) {
                return false;
            }
            char esc = s[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool ParseJsonBool(const std::string& s, size_t& pos, bool& out) {
    SkipWhitespace(s, pos);
    if (s.compare(pos, 4, "true") == 0) {
        pos += 4;
        out = true;
        return true;
    }
    if (s.compare(pos, 5, "false") == 0) {
        pos += 5;
        out = false;
        return true;
    }
    return false;
}

bool ParseJsonInt(const std::string& s, size_t& pos, int& out) {
    SkipWhitespace(s, pos);
    size_t start = pos;
    if (pos < s.size() && (s[pos] == '-' || s[pos] == '+')) {
        ++pos;
    }
    size_t digitStart = pos;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
    if (pos == digitStart) {
        pos = start;
        return false;
    }
    try {
        out = std::stoi(s.substr(start, pos - start));
        return true;
    } catch (...) {
        pos = start;
        return false;
    }
}

bool SkipJsonValue(const std::string& s, size_t& pos) {
    SkipWhitespace(s, pos);
    if (pos >= s.size()) {
        return false;
    }
    char c = s[pos];
    if (c == '"') {
        std::string ignored;
        return ParseJsonString(s, pos, ignored);
    }
    if (c == '{' || c == '[') {
        char open = c;
        char close = (c == '{') ? '}' : ']';
        int depth = 0;
        while (pos < s.size()) {
            char ch = s[pos];
            if (ch == '"') {
                std::string ignored;
                if (!ParseJsonString(s, pos, ignored)) {
                    return false;
                }
                continue;
            }
            if (ch == open) {
                ++depth;
            } else if (ch == close) {
                --depth;
                if (depth == 0) {
                    ++pos;
                    return true;
                }
            }
            ++pos;
        }
        return false;
    }
    // Primitive token (number, bool, null)
    while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
           !std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
    return true;
}

std::string EscapeJsonString(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

bool ParseJsonStringArray(const std::string& s, size_t& pos, std::vector<std::string>& out) {
    SkipWhitespace(s, pos);
    if (pos >= s.size() || s[pos] != '[') {
        return false;
    }
    ++pos;
    out.clear();

    while (pos < s.size()) {
        SkipWhitespace(s, pos);
        if (pos < s.size() && s[pos] == ']') {
            ++pos;
            return true;
        }
        std::string item;
        if (!ParseJsonString(s, pos, item)) {
            return false;
        }
        if (!item.empty() && std::find(out.begin(), out.end(), item) == out.end()) {
            out.push_back(std::move(item));
        }
        SkipWhitespace(s, pos);
        if (pos < s.size() && s[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < s.size() && s[pos] == ']') {
            ++pos;
            return true;
        }
        return false;
    }
    return false;
}

const char* AfterSwitchToString(AfterSwitchBehavior b) {
    switch (b) {
        case AfterSwitchBehavior::BounceBack: return "bounce_back";
        case AfterSwitchBehavior::WrapOpposite: return "wrap_opposite";
        case AfterSwitchBehavior::StayRequireLeave: return "stay_require_leave";
    }
    return "bounce_back";
}

AfterSwitchBehavior AfterSwitchFromString(const std::string& str) {
    if (str == "wrap_opposite") return AfterSwitchBehavior::WrapOpposite;
    if (str == "stay_require_leave") return AfterSwitchBehavior::StayRequireLeave;
    return AfterSwitchBehavior::BounceBack;
}

}  // namespace

bool AppSettings::IsMonitorDisabled(const std::string& monitorId) const {
    if (monitorId.empty()) return false;
    return std::find(disabledMonitorIds.begin(), disabledMonitorIds.end(), monitorId) !=
           disabledMonitorIds.end();
}

void AppSettings::SetMonitorDisabled(const std::string& monitorId, bool disabled) {
    if (monitorId.empty()) return;
    auto it = std::find(disabledMonitorIds.begin(), disabledMonitorIds.end(), monitorId);
    if (disabled) {
        if (it == disabledMonitorIds.end()) {
            disabledMonitorIds.push_back(monitorId);
        }
    } else if (it != disabledMonitorIds.end()) {
        disabledMonitorIds.erase(it);
    }
}

void AppSettings::Clamp() {
    mouseDwellMs = ClampInt(mouseDwellMs, 50, 3000);
    edgeThresholdPx = ClampInt(edgeThresholdPx, 1, 24);
    cornerDeadZonePx = ClampInt(cornerDeadZonePx, 0, 300);
    cooldownMs = ClampInt(cooldownMs, 100, 3000);
    bounceDistancePx = ClampInt(bounceDistancePx, 8, 120);
    touchpadDwellMs = ClampInt(touchpadDwellMs, 50, 3000);
    touchpadPushThreshold = ClampInt(touchpadPushThreshold, 10, 200);
    if (touchpadSwipeFingers != 3 && touchpadSwipeFingers != 4) {
        touchpadSwipeFingers = 3;
    }
    int behaviorInt = static_cast<int>(afterSwitch);
    if (behaviorInt < 0 || behaviorInt > 2) {
        afterSwitch = AfterSwitchBehavior::BounceBack;
    }
    // Deduplicate & drop empties from disabledMonitorIds
    std::vector<std::string> cleaned;
    for (const auto& id : disabledMonitorIds) {
        if (!id.empty() && std::find(cleaned.begin(), cleaned.end(), id) == cleaned.end()) {
            cleaned.push_back(id);
        }
    }
    disabledMonitorIds = std::move(cleaned);
}

std::string SerializeSettingsJson(const AppSettings& raw) {
    AppSettings s = raw;
    s.Clamp();
    std::ostringstream oss;
    oss << "{\n"
        << "  \"enabled\": " << (s.enabled ? "true" : "false") << ",\n"
        << "  \"mouseDwellMs\": " << s.mouseDwellMs << ",\n"
        << "  \"edgeThresholdPx\": " << s.edgeThresholdPx << ",\n"
        << "  \"cornerDeadZonePx\": " << s.cornerDeadZonePx << ",\n"
        << "  \"enableLeftEdge\": " << (s.enableLeftEdge ? "true" : "false") << ",\n"
        << "  \"enableRightEdge\": " << (s.enableRightEdge ? "true" : "false") << ",\n"
        << "  \"cooldownMs\": " << s.cooldownMs << ",\n"
        << "  \"afterSwitch\": \"" << AfterSwitchToString(s.afterSwitch) << "\",\n"
        << "  \"bounceDistancePx\": " << s.bounceDistancePx << ",\n"
        << "  \"disabledMonitorIds\": [";
    for (size_t i = 0; i < s.disabledMonitorIds.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << "\"" << EscapeJsonString(s.disabledMonitorIds[i]) << "\"";
    }
    oss << "],\n"
        << "  \"allowSwitchOverRemoteDesktop\": " << (s.allowSwitchOverRemoteDesktop ? "true" : "false") << ",\n"
        << "  \"pauseWhenMouseButtonDown\": " << (s.pauseWhenMouseButtonDown ? "true" : "false") << ",\n"
        << "  \"pauseInFullscreenApps\": " << (s.pauseInFullscreenApps ? "true" : "false") << ",\n"
        << "  \"showEdgeIndicator\": " << (s.showEdgeIndicator ? "true" : "false") << ",\n"
        << "  \"touchpadEnabled\": " << (s.touchpadEnabled ? "true" : "false") << ",\n"
        << "  \"useSeparateTouchpadDwell\": " << (s.useSeparateTouchpadDwell ? "true" : "false") << ",\n"
        << "  \"touchpadDwellMs\": " << s.touchpadDwellMs << ",\n"
        << "  \"touchpadEdgePushEnabled\": " << (s.touchpadEdgePushEnabled ? "true" : "false") << ",\n"
        << "  \"touchpadPushThreshold\": " << s.touchpadPushThreshold << ",\n"
        << "  \"touchpadSwipeGestureEnabled\": " << (s.touchpadSwipeGestureEnabled ? "true" : "false") << ",\n"
        << "  \"touchpadSwipeFingers\": " << s.touchpadSwipeFingers << ",\n"
        << "  \"invertTouchpadDirection\": " << (s.invertTouchpadDirection ? "true" : "false") << ",\n"
        << "  \"startWithWindows\": " << (s.startWithWindows ? "true" : "false") << ",\n"
        << "  \"startMinimizedToTray\": " << (s.startMinimizedToTray ? "true" : "false") << "\n"
        << "}\n";
    return oss.str();
}

bool DeserializeSettingsJson(const std::string& json, AppSettings& outSettings) {
    AppSettings parsed;
    size_t pos = 0;
    SkipWhitespace(json, pos);
    if (pos >= json.size() || json[pos] != '{') {
        return false;
    }
    ++pos;

    while (pos < json.size()) {
        SkipWhitespace(json, pos);
        if (pos < json.size() && json[pos] == '}') {
            ++pos;
            parsed.Clamp();
            outSettings = parsed;
            return true;
        }

        std::string key;
        if (!ParseJsonString(json, pos, key)) {
            return false;
        }
        SkipWhitespace(json, pos);
        if (pos >= json.size() || json[pos] != ':') {
            return false;
        }
        ++pos;
        SkipWhitespace(json, pos);

        bool ok = true;
        if (key == "enabled") ok = ParseJsonBool(json, pos, parsed.enabled);
        else if (key == "mouseDwellMs") ok = ParseJsonInt(json, pos, parsed.mouseDwellMs);
        else if (key == "edgeThresholdPx") ok = ParseJsonInt(json, pos, parsed.edgeThresholdPx);
        else if (key == "cornerDeadZonePx") ok = ParseJsonInt(json, pos, parsed.cornerDeadZonePx);
        else if (key == "enableLeftEdge") ok = ParseJsonBool(json, pos, parsed.enableLeftEdge);
        else if (key == "enableRightEdge") ok = ParseJsonBool(json, pos, parsed.enableRightEdge);
        else if (key == "cooldownMs") ok = ParseJsonInt(json, pos, parsed.cooldownMs);
        else if (key == "afterSwitch") {
            std::string val;
            int intVal = 0;
            if (ParseJsonString(json, pos, val)) {
                parsed.afterSwitch = AfterSwitchFromString(val);
            } else if (ParseJsonInt(json, pos, intVal)) {
                parsed.afterSwitch = static_cast<AfterSwitchBehavior>(intVal);
            } else {
                ok = false;
            }
        }
        else if (key == "bounceDistancePx") ok = ParseJsonInt(json, pos, parsed.bounceDistancePx);
        else if (key == "disabledMonitorIds") ok = ParseJsonStringArray(json, pos, parsed.disabledMonitorIds);
        else if (key == "allowSwitchOverRemoteDesktop") ok = ParseJsonBool(json, pos, parsed.allowSwitchOverRemoteDesktop);
        else if (key == "pauseWhenMouseButtonDown") ok = ParseJsonBool(json, pos, parsed.pauseWhenMouseButtonDown);
        else if (key == "pauseInFullscreenApps") ok = ParseJsonBool(json, pos, parsed.pauseInFullscreenApps);
        else if (key == "showEdgeIndicator") ok = ParseJsonBool(json, pos, parsed.showEdgeIndicator);
        else if (key == "touchpadEnabled") ok = ParseJsonBool(json, pos, parsed.touchpadEnabled);
        else if (key == "useSeparateTouchpadDwell") ok = ParseJsonBool(json, pos, parsed.useSeparateTouchpadDwell);
        else if (key == "touchpadDwellMs") ok = ParseJsonInt(json, pos, parsed.touchpadDwellMs);
        else if (key == "touchpadEdgePushEnabled") ok = ParseJsonBool(json, pos, parsed.touchpadEdgePushEnabled);
        else if (key == "touchpadPushThreshold") ok = ParseJsonInt(json, pos, parsed.touchpadPushThreshold);
        else if (key == "touchpadSwipeGestureEnabled") ok = ParseJsonBool(json, pos, parsed.touchpadSwipeGestureEnabled);
        else if (key == "touchpadSwipeFingers") ok = ParseJsonInt(json, pos, parsed.touchpadSwipeFingers);
        else if (key == "invertTouchpadDirection") ok = ParseJsonBool(json, pos, parsed.invertTouchpadDirection);
        else if (key == "startWithWindows") ok = ParseJsonBool(json, pos, parsed.startWithWindows);
        else if (key == "startMinimizedToTray") ok = ParseJsonBool(json, pos, parsed.startMinimizedToTray);
        else ok = SkipJsonValue(json, pos);

        if (!ok) {
            return false;
        }

        SkipWhitespace(json, pos);
        if (pos < json.size() && json[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < json.size() && json[pos] == '}') {
            ++pos;
            parsed.Clamp();
            outSettings = parsed;
            return true;
        }
        return false;
    }

    return false;
}

}  // namespace edgedesktop
