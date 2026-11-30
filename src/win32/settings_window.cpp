#include "win32/settings_window.h"
#include "win32/tray_icon.h"

#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace edgedesktop::win32 {

namespace {

constexpr wchar_t kSettingsClassName[] = L"EdgeDesktop_SettingsWnd";

enum ControlId : int {
    kIdEnabled = 1,

    // Mouse edge switching
    kIdMouseDwell,
    kIdCooldown,
    kIdEnableLeftEdge,
    kIdEnableRightEdge,
    kIdEdgeThreshold,
    kIdCornerDeadZone,
    kIdAfterSwitch,
    kIdBounceDistance,

    // Multi-monitor per-display toggle
    kIdMonitorToggle,

    // Touchpad support
    kIdTouchpadEnabled,
    kIdUseSeparateTouchpadDwell,
    kIdTouchpadDwell,
    kIdTouchpadEdgePush,
    kIdTouchpadPushThreshold,
    kIdTouchpadSwipeGesture,
    kIdTouchpadSwipeFingers,
    kIdInvertTouchpadDirection,

    // Remote Desktop, smart guards & system
    kIdAllowSwitchOverRdp,
    kIdShowEdgeIndicator,
    kIdPauseWhenButtonDown,
    kIdPauseInFullscreen,
    kIdStartWithWindows,
    kIdStartMinimized
};

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

Gdiplus::Color ToGpColor(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = std::min(r * 2.0f, std::min(w, h));
    if (d <= 0.0f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundedRect(Gdiplus::Graphics& g,
                     const Gdiplus::Brush& brush,
                     float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath path;
    AddRoundedRectPath(path, x, y, w, h, r);
    g.FillPath(&brush, &path);
}

void DrawRoundedRect(Gdiplus::Graphics& g,
                     const Gdiplus::Pen& pen,
                     float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath path;
    AddRoundedRectPath(path, x, y, w, h, r);
    g.DrawPath(&pen, &path);
}

bool PtInRectXY(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

}  // namespace

SettingsWindow::~SettingsWindow() {
    Shutdown();
}

bool SettingsWindow::Initialize(HINSTANCE hInstance,
                                const AppSettings& initialSettings,
                                const std::vector<MonitorInfo>& monitors,
                                bool hasPrecisionTouchpad,
                                bool hasAnyTouchpad,
                                Callbacks callbacks) {
    hInstance_ = hInstance;
    settings_ = initialSettings;
    monitors_ = monitors;
    hasPrecisionTouchpad_ = hasPrecisionTouchpad;
    hasAnyTouchpad_ = hasAnyTouchpad;
    callbacks_ = std::move(callbacks);

    Gdiplus::GdiplusStartupInput gdipInput;
    if (Gdiplus::GdiplusStartup(&gdiplusToken_, &gdipInput, nullptr) != Gdiplus::Ok) {
        return false;
    }

    palette_ = GetCurrentThemePalette();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInstance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kSettingsClassName;
    RegisterClassExW(&wc);

    int initW = 680;
    int initH = 740;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int x = std::max(40, (screenW - initW) / 2);
    int y = std::max(40, (screenH - initH) / 2);

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW,
        kSettingsClassName,
        L"EdgeDesktop \u2014 Virtual Desktop Edge Switcher",
        WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN,
        x, y, initW, initH,
        nullptr, nullptr, hInstance_, this);

    if (!hwnd_) {
        return false;
    }

    dpi_ = GetWindowDpi(hwnd_);

    // Resize to DPI-aware dimensions
    int scaledW = S(680);
    int scaledH = std::min(S(760), std::max(S(560), screenH - S(100)));
    SetWindowPos(hwnd_, nullptr,
                 std::max(20, (screenW - scaledW) / 2),
                 std::max(20, (screenH - scaledH) / 2),
                 scaledW, scaledH,
                 SWP_NOZORDER | SWP_NOACTIVATE);

    hIconBig_ = CreateAppIcon(48, settings_.enabled, palette_.accent);
    hIconSmall_ = CreateAppIcon(16, settings_.enabled, palette_.accent);
    SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconBig_));
    SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSmall_));

    ApplyWin11WindowStyle(hwnd_, palette_.isDark);
    RebuildLayout();
    UpdateScrollbar();
    return true;
}

void SettingsWindow::Shutdown() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (hIconBig_) {
        DestroyIcon(hIconBig_);
        hIconBig_ = nullptr;
    }
    if (hIconSmall_) {
        DestroyIcon(hIconSmall_);
        hIconSmall_ = nullptr;
    }
    if (gdiplusToken_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
    }
}

void SettingsWindow::ShowAndFocus() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::Hide() {
    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

bool SettingsWindow::IsVisible() const {
    return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE;
}

void SettingsWindow::UpdateSettings(const AppSettings& settings) {
    settings_ = settings;
    RebuildLayout();
    UpdateScrollbar();
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::UpdateMonitors(const std::vector<MonitorInfo>& monitors) {
    monitors_ = monitors;
    RebuildLayout();
    UpdateScrollbar();
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::UpdateHardwareStatus(bool hasPrecisionTouchpad, bool hasAnyTouchpad) {
    hasPrecisionTouchpad_ = hasPrecisionTouchpad;
    hasAnyTouchpad_ = hasAnyTouchpad;
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::RefreshTheme() {
    palette_ = GetCurrentThemePalette();
    if (hwnd_) {
        ApplyWin11WindowStyle(hwnd_, palette_.isDark);
        if (hIconBig_) DestroyIcon(hIconBig_);
        if (hIconSmall_) DestroyIcon(hIconSmall_);
        hIconBig_ = CreateAppIcon(48, settings_.enabled, palette_.accent);
        hIconSmall_ = CreateAppIcon(16, settings_.enabled, palette_.accent);
        SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconBig_));
        SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSmall_));
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

LRESULT CALLBACK SettingsWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->WndProc(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::WndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;  // Double-buffered in WM_PAINT

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd_, &ps);
            Paint(hdc);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_SIZE:
            RebuildLayout();
            UpdateScrollbar();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = S(540);
            mmi->ptMinTrackSize.y = S(460);
            return 0;
        }

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd_, nullptr,
                             suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RebuildLayout();
            UpdateScrollbar();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case WM_VSCROLL: {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd_, SB_VERT, &si);

            int newPos = si.nPos;
            switch (LOWORD(wParam)) {
                case SB_LINEUP: newPos -= S(36); break;
                case SB_LINEDOWN: newPos += S(36); break;
                case SB_PAGEUP: newPos -= static_cast<int>(si.nPage); break;
                case SB_PAGEDOWN: newPos += static_cast<int>(si.nPage); break;
                case SB_THUMBTRACK: newPos = si.nTrackPos; break;
                case SB_TOP: newPos = 0; break;
                case SB_BOTTOM: newPos = si.nMax; break;
                default: break;
            }
            int maxScroll = std::max(0, si.nMax - static_cast<int>(si.nPage) + 1);
            newPos = std::max(0, std::min(newPos, maxScroll));
            if (newPos != scrollY_) {
                scrollY_ = newPos;
                SetScrollPos(hwnd_, SB_VERT, scrollY_, TRUE);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
            HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;

        case WM_MOUSEMOVE:
            if (!trackingMouseLeave_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
                trackingMouseLeave_ = true;
            }
            HandleMouseMove(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_MOUSELEAVE:
            trackingMouseLeave_ = false;
            hoverItemIdx_ = -1;
            hoverSubIndex_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_LBUTTONDOWN:
            SetFocus(hwnd_);
            HandleMouseDown(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_LBUTTONUP:
            HandleMouseUp();
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            } else if (wParam == VK_DOWN) {
                HandleMouseWheel(-WHEEL_DELTA);
                return 0;
            } else if (wParam == VK_UP) {
                HandleMouseWheel(WHEEL_DELTA);
                return 0;
            }
            break;

        case WM_CLOSE:
            // Keep running cleanly in the Windows 11 System Tray
            Hide();
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void SettingsWindow::RebuildLayout() {
    items_.clear();
    if (!hwnd_) return;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int clientW = std::max(S(480), static_cast<int>(rc.right - rc.left));
    int marginX = S(24);
    int cardW = clientW - marginX * 2;
    int y = S(18);

    auto addHeader = [&]() {
        LayoutItem item;
        item.kind = ItemKind::HeaderBanner;
        item.rect = {marginX, y, marginX + cardW, y + S(98)};

        int btnW = S(112);
        int btnH = S(30);
        int btnY = item.rect.bottom - S(14) - btnH;
        btnTestNextRect_ = {item.rect.right - S(16) - btnW, btnY, item.rect.right - S(16), btnY + btnH};
        btnTestPrevRect_ = {btnTestNextRect_.left - S(8) - btnW, btnY, btnTestNextRect_.left - S(8), btnY + btnH};

        items_.push_back(std::move(item));
        y += S(98) + S(14);
    };

    auto addSection = [&](const wchar_t* title) {
        LayoutItem item;
        item.kind = ItemKind::SectionTitle;
        item.title = title;
        item.rect = {marginX, y, marginX + cardW, y + S(28)};
        items_.push_back(std::move(item));
        y += S(30);
    };

    auto addToggle = [&](int id, const wchar_t* title, const wchar_t* subtitle, bool disabled = false) {
        LayoutItem item;
        item.kind = ItemKind::Toggle;
        item.id = id;
        item.title = title;
        item.subtitle = subtitle;
        item.isDisabled = disabled;
        int h = S(62);
        item.rect = {marginX, y, marginX + cardW, y + h};
        int toggleW = S(44);
        int toggleH = S(22);
        int tx = item.rect.right - S(18) - toggleW;
        int ty = item.rect.top + (h - toggleH) / 2;
        item.controlRect = {tx, ty, tx + toggleW, ty + toggleH};
        items_.push_back(std::move(item));
        y += h + S(6);
    };

    auto addSlider = [&](int id, const wchar_t* title, const wchar_t* subtitle,
                         int minV, int maxV, int step, const wchar_t* unit, bool disabled = false) {
        LayoutItem item;
        item.kind = ItemKind::Slider;
        item.id = id;
        item.title = title;
        item.subtitle = subtitle;
        item.minVal = minV;
        item.maxVal = maxV;
        item.step = step;
        item.unit = unit;
        item.isDisabled = disabled;
        int h = S(82);
        item.rect = {marginX, y, marginX + cardW, y + h};
        int trackLeft = item.rect.left + S(18);
        int trackRight = item.rect.right - S(92);
        int trackY = item.rect.bottom - S(22);
        item.controlRect = {trackLeft, trackY - S(12), trackRight, trackY + S(12)};
        items_.push_back(std::move(item));
        y += h + S(6);
    };

    auto addSegmented = [&](int id, const wchar_t* title, const wchar_t* subtitle,
                            std::vector<std::wstring> opts, bool disabled = false) {
        LayoutItem item;
        item.kind = ItemKind::Segmented;
        item.id = id;
        item.title = title;
        item.subtitle = subtitle;
        item.options = std::move(opts);
        item.isDisabled = disabled;
        int h = S(86);
        item.rect = {marginX, y, marginX + cardW, y + h};
        item.controlRect = {item.rect.left + S(18), item.rect.bottom - S(38),
                            item.rect.right - S(18), item.rect.bottom - S(10)};
        items_.push_back(std::move(item));
        y += h + S(6);
    };

    auto addFooter = [&]() {
        y += S(10);
        LayoutItem item;
        item.kind = ItemKind::FooterActions;
        int h = S(50);
        item.rect = {marginX, y, marginX + cardW, y + h};
        int btnH = S(34);
        int btnY = y + S(6);
        btnResetRect_ = {marginX, btnY, marginX + S(156), btnY + btnH};
        btnExitRect_ = {marginX + cardW - S(136), btnY, marginX + cardW, btnY + btnH};
        items_.push_back(std::move(item));
        y += h + S(20);
    };

    // Build all sections
    addHeader();

    addToggle(kIdEnabled,
              L"Enable Virtual Desktop Switching",
              L"Switch Windows 11 virtual desktops automatically from screen edges or touchpad");

    y += S(8);
    addSection(L"Mouse Edge Switching");
    bool masterOff = !settings_.enabled;

    addSlider(kIdMouseDwell,
              L"Edge Dwell Time (Mouse)",
              L"How long the mouse must stay on the screen edge before switching desktops",
              50, 2000, 25, L"ms", masterOff);

    addSlider(kIdCooldown,
              L"Switch Cooldown",
              L"Minimum delay before another desktop switch can trigger",
              100, 2500, 50, L"ms", masterOff);

    addToggle(kIdEnableLeftEdge,
              L"Left Screen Edge",
              L"Switch to the previous virtual desktop on the outermost left monitor edge",
              masterOff);

    addToggle(kIdEnableRightEdge,
              L"Right Screen Edge",
              L"Switch to the next virtual desktop on the outermost right monitor edge",
              masterOff);

    addSlider(kIdEdgeThreshold,
              L"Edge Trigger Zone Width",
              L"Distance in pixels from the outer edge that counts as touching the edge",
              1, 16, 1, L"px", masterOff);

    addSlider(kIdCornerDeadZone,
              L"Corner Dead Zone",
              L"Ignore top and bottom corners to prevent triggering on Close (X) or Start button",
              0, 240, 10, L"px", masterOff);

    addSegmented(kIdAfterSwitch,
                 L"Cursor Behavior After Switching",
                 L"Choose what happens to your cursor right after switching virtual desktops",
                 {L"Bounce Back", L"Wrap Opposite Edge", L"Stay (Require Leave)"},
                 masterOff);

    addSlider(kIdBounceDistance,
              L"Bounce / Wrap Inset Distance",
              L"How many pixels inward the cursor moves after switching",
              8, 100, 4, L"px",
              masterOff || settings_.afterSwitch == AfterSwitchBehavior::StayRequireLeave);

    y += S(8);
    addSection(L"Displays & Multi-Monitor");

    // Interactive proportional multi-monitor layout diagram card
    {
        LayoutItem mapItem;
        mapItem.kind = ItemKind::MonitorMap;
        mapItem.isDisabled = masterOff;
        int mapH = S(156);
        mapItem.rect = {marginX, y, marginX + cardW, y + mapH};

        int refW = S(86);
        int refH = S(26);
        btnRefreshMonitorsRect_ = {
            mapItem.rect.right - S(16) - refW,
            mapItem.rect.top + S(12),
            mapItem.rect.right - S(16),
            mapItem.rect.top + S(12) + refH
        };

        monitorTileRects_.clear();
        if (!monitors_.empty()) {
            int minL = monitors_[0].bounds.left;
            int minT = monitors_[0].bounds.top;
            int maxR = monitors_[0].bounds.right;
            int maxB = monitors_[0].bounds.bottom;
            for (const auto& m : monitors_) {
                minL = std::min(minL, m.bounds.left);
                minT = std::min(minT, m.bounds.top);
                maxR = std::max(maxR, m.bounds.right);
                maxB = std::max(maxB, m.bounds.bottom);
            }
            int spanW = std::max(1, maxR - minL);
            int spanH = std::max(1, maxB - minT);

            int padX = S(22);
            int areaTop = mapItem.rect.top + S(52);
            int areaBottom = mapItem.rect.bottom - S(14);
            int areaW = std::max(S(120), cardW - padX * 2);
            int areaH = std::max(S(50), areaBottom - areaTop);

            double scaleX = static_cast<double>(areaW) / static_cast<double>(spanW);
            double scaleY = static_cast<double>(areaH) / static_cast<double>(spanH);
            double scale = std::min(scaleX, scaleY);

            int totalDrawW = static_cast<int>(std::round(spanW * scale));
            int totalDrawH = static_cast<int>(std::round(spanH * scale));
            int originX = mapItem.rect.left + (cardW - totalDrawW) / 2;
            int originY = areaTop + (areaH - totalDrawH) / 2;
            int tileGap = S(3);

            for (const auto& m : monitors_) {
                int l = originX + static_cast<int>(std::round((m.bounds.left - minL) * scale)) + tileGap;
                int t = originY + static_cast<int>(std::round((m.bounds.top - minT) * scale)) + tileGap;
                int r = originX + static_cast<int>(std::round((m.bounds.right - minL) * scale)) - tileGap;
                int b = originY + static_cast<int>(std::round((m.bounds.bottom - minT) * scale)) - tileGap;
                if (r - l < S(36)) r = l + S(36);
                if (b - t < S(28)) b = t + S(28);
                monitorTileRects_.push_back(RECT{l, t, r, b});
            }
        }

        items_.push_back(std::move(mapItem));
        y += mapH + S(6);
    }

    // Individual toggle card for each connected display
    for (int i = 0; i < static_cast<int>(monitors_.size()); ++i) {
        const MonitorInfo& m = monitors_[i];
        bool monEnabled = !settings_.IsMonitorDisabled(m.id);

        std::wstring title = Utf8ToWide(m.name);
        if (m.isPrimary) {
            title += L" \u2022 Primary";
        }

        std::wostringstream sub;
        sub << m.bounds.Width() << L" \u00D7 " << m.bounds.Height()
            << L" (" << m.bounds.left << L", " << m.bounds.top << L") \u2014 "
            << (monEnabled ? L"Switches virtual desktops"
                           : L"Locked \u2014 windows stay fixed across all desktops");

        LayoutItem item;
        item.kind = ItemKind::Toggle;
        item.id = kIdMonitorToggle;
        item.monitorIndex = i;
        item.title = std::move(title);
        item.subtitle = sub.str();
        item.isDisabled = masterOff;
        int h = S(62);
        item.rect = {marginX, y, marginX + cardW, y + h};
        int toggleW = S(44);
        int toggleH = S(22);
        int tx = item.rect.right - S(18) - toggleW;
        int ty = item.rect.top + (h - toggleH) / 2;
        item.controlRect = {tx, ty, tx + toggleW, ty + toggleH};
        items_.push_back(std::move(item));
        y += h + S(6);
    }

    y += S(8);
    addSection(L"Touchpad Support");
    bool tpDisabled = masterOff || !settings_.touchpadEnabled;

    addToggle(kIdTouchpadEnabled,
              L"Enable Touchpad Support",
              L"Support Windows Precision Touchpads and laptop touchpads for edge switching & gestures",
              masterOff);

    addToggle(kIdUseSeparateTouchpadDwell,
              L"Separate Touchpad Edge Dwell Time",
              L"Use a dedicated edge hold duration when moving the pointer with a touchpad",
              tpDisabled);

    addSlider(kIdTouchpadDwell,
              L"Edge Dwell Time (Touchpad)",
              L"How long the touchpad cursor must stay on the screen edge before switching",
              50, 2000, 25, L"ms",
              tpDisabled || !settings_.useSeparateTouchpadDwell);

    addToggle(kIdTouchpadEdgePush,
              L"Touchpad Edge Push-Through",
              L"Continue sliding finger past the screen edge to trigger a switch faster",
              tpDisabled);

    addSlider(kIdTouchpadPushThreshold,
              L"Edge Push-Through Distance",
              L"Lower values trigger faster when pushing past the edge with a touchpad",
              15, 160, 5, L"units",
              tpDisabled || !settings_.touchpadEdgePushEnabled);

    addToggle(kIdTouchpadSwipeGesture,
              L"Precision Touchpad Multi-Finger Swipe",
              L"Swipe horizontally on your Precision Touchpad to switch desktops anywhere on screen",
              tpDisabled);

    addSegmented(kIdTouchpadSwipeFingers,
                 L"Multi-Finger Swipe Count",
                 L"Choose 3-finger or 4-finger horizontal swipe (Windows Precision Touchpad)",
                 {L"3 Fingers", L"4 Fingers"},
                 tpDisabled || !settings_.touchpadSwipeGestureEnabled);

    addToggle(kIdInvertTouchpadDirection,
              L"Invert Touchpad Swipe Direction",
              L"Reverse horizontal swipe direction (natural scrolling style)",
              tpDisabled || !settings_.touchpadSwipeGestureEnabled);

    y += S(8);
    addSection(L"Remote Desktop, Smart Guards & System");

    addToggle(kIdAllowSwitchOverRdp,
              L"Switch Past Fullscreen Remote Desktop",
              L"Release RDP / VM keyboard capture so local Windows 11 desktops switch instead of the remote session",
              masterOff);

    addToggle(kIdShowEdgeIndicator,
              L"Visual Edge Dwell Indicator",
              L"Show a subtle Windows 11 accent progress bar along the active screen edge",
              masterOff);

    addToggle(kIdPauseWhenButtonDown,
              L"Pause While Dragging (Preserve Snap Assist)",
              L"Do not switch desktops while holding a mouse button to drag or snap windows",
              masterOff);

    addToggle(kIdPauseInFullscreen,
              L"Pause in Other Fullscreen Apps & Games",
              L"Suspend switching on a monitor running a fullscreen game or video (Remote Desktop allowed above)",
              masterOff);

    addToggle(kIdStartWithWindows,
              L"Start with Windows",
              L"Launch EdgeDesktop automatically when you sign in to Windows 11");

    addToggle(kIdStartMinimized,
              L"Start Minimized to System Tray",
              L"Keep settings window hidden on startup (click the tray icon anytime to open)");

    addFooter();
    contentHeight_ = y;
}

void SettingsWindow::UpdateScrollbar() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));

    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = std::max(0, contentHeight_ - 1);
    si.nPage = static_cast<UINT>(viewH);
    int maxScroll = std::max(0, contentHeight_ - viewH);
    scrollY_ = std::max(0, std::min(scrollY_, maxScroll));
    si.nPos = scrollY_;
    SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
}

void SettingsWindow::Paint(HDC hdc) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int w = std::max(1, static_cast<int>(rc.right - rc.left));
    int h = std::max(1, static_cast<int>(rc.bottom - rc.top));

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        // Background
        Gdiplus::SolidBrush bgBrush(ToGpColor(palette_.windowBg));
        g.FillRectangle(&bgBrush, 0, 0, w, h);

        Gdiplus::FontFamily fontFamily(L"Segoe UI Variable Text");
        Gdiplus::FontFamily fallbackFamily(L"Segoe UI");
        const Gdiplus::FontFamily& fam =
            (fontFamily.GetLastStatus() == Gdiplus::Ok) ? fontFamily : fallbackFamily;

        Gdiplus::Font fontBannerTitle(&fam, static_cast<float>(S(20)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontSection(&fam, static_cast<float>(S(14)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontTitle(&fam, static_cast<float>(S(14)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fontSub(&fam, static_cast<float>(S(12)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fontValue(&fam, static_cast<float>(S(13)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fontBadge(&fam, static_cast<float>(S(11)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::SolidBrush textPrimary(ToGpColor(palette_.textPrimary));
        Gdiplus::SolidBrush textSecondary(ToGpColor(palette_.textSecondary));
        Gdiplus::SolidBrush textDisabled(ToGpColor(palette_.textSecondary, 120));
        Gdiplus::SolidBrush accentBrush(ToGpColor(palette_.accent));
        Gdiplus::SolidBrush cardBrush(ToGpColor(palette_.cardBg));
        Gdiplus::SolidBrush cardHoverBrush(ToGpColor(palette_.cardHoverBg));
        Gdiplus::Pen cardBorderPen(ToGpColor(palette_.cardBorder), 1.0f);

        Gdiplus::StringFormat sfLeft;
        sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        sfLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::StringFormat sfRight;
        sfRight.SetAlignment(Gdiplus::StringAlignmentFar);
        sfRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfRight.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        float cardRadius = static_cast<float>(S(8));

        for (int idx = 0; idx < static_cast<int>(items_.size()); ++idx) {
            const LayoutItem& item = items_[idx];
            int top = item.rect.top - scrollY_;
            int bottom = item.rect.bottom - scrollY_;
            if (bottom < -20 || top > h + 20) {
                continue;  // Off-screen culling
            }

            float rx = static_cast<float>(item.rect.left);
            float ry = static_cast<float>(top);
            float rw = static_cast<float>(item.rect.right - item.rect.left);
            float rh = static_cast<float>(item.rect.bottom - item.rect.top);

            if (item.kind == ItemKind::HeaderBanner) {
                FillRoundedRect(g, cardBrush, rx, ry, rw, rh, cardRadius);
                DrawRoundedRect(g, cardBorderPen, rx, ry, rw, rh, cardRadius);

                // Accent left bar
                FillRoundedRect(g, accentBrush, rx + S(1), ry + S(12), static_cast<float>(S(4)),
                                rh - S(24), static_cast<float>(S(2)));

                // App title
                Gdiplus::RectF titleRc(rx + S(18), ry + S(12), rw - S(160), static_cast<float>(S(28)));
                g.DrawString(L"EdgeDesktop", -1, &fontBannerTitle, titleRc, &sfLeft, &textPrimary);

                // Active / Paused badge
                const wchar_t* badgeText = settings_.enabled ? L"ACTIVE" : L"PAUSED";
                Gdiplus::SolidBrush badgeBg(ToGpColor(
                    settings_.enabled ? palette_.badgeActiveBg : palette_.badgePausedBg));
                Gdiplus::SolidBrush badgeFg(ToGpColor(
                    settings_.enabled ? palette_.badgeActiveText : palette_.badgePausedText));
                float badgeW = static_cast<float>(S(68));
                float badgeH = static_cast<float>(S(22));
                float badgeX = rx + rw - S(16) - badgeW;
                float badgeY = ry + S(14);
                FillRoundedRect(g, badgeBg, badgeX, badgeY, badgeW, badgeH, static_cast<float>(S(11)));
                Gdiplus::RectF badgeRc(badgeX, badgeY, badgeW, badgeH);
                g.DrawString(badgeText, -1, &fontBadge, badgeRc, &sfCenter, &badgeFg);

                // Hardware / Display / Touchpad status subtitle
                std::wostringstream hwOss;
                hwOss << monitors_.size() << (monitors_.size() == 1 ? L" display" : L" displays")
                      << L" \u2022 ";
                if (hasPrecisionTouchpad_) {
                    hwOss << L"Windows Precision Touchpad detected";
                } else if (hasAnyTouchpad_) {
                    hwOss << L"Touchpad detected";
                } else {
                    hwOss << L"Mouse ready (Touchpad auto-detects)";
                }
                std::wstring hwStatus = hwOss.str();
                Gdiplus::RectF subRc(rx + S(18), ry + S(42), rw - S(36), static_cast<float>(S(18)));
                g.DrawString(hwStatus.c_str(), -1, &fontSub, subRc, &sfLeft, &textSecondary);

                // Test buttons: <- Previous / Next ->
                auto drawBannerBtn = [&](const RECT& r, const wchar_t* label, bool hovered) {
                    float bx = static_cast<float>(r.left);
                    float by = static_cast<float>(r.top - scrollY_);
                    float bw = static_cast<float>(r.right - r.left);
                    float bh = static_cast<float>(r.bottom - r.top);
                    Gdiplus::SolidBrush btnB(ToGpColor(hovered ? palette_.buttonHoverBg : palette_.buttonBg));
                    Gdiplus::Pen btnP(ToGpColor(palette_.buttonBorder), 1.0f);
                    FillRoundedRect(g, btnB, bx, by, bw, bh, static_cast<float>(S(5)));
                    DrawRoundedRect(g, btnP, bx, by, bw, bh, static_cast<float>(S(5)));
                    Gdiplus::RectF tr(bx, by, bw, bh);
                    g.DrawString(label, -1, &fontSub, tr, &sfCenter, &textPrimary);
                };

                Gdiplus::RectF hintRc(rx + S(18), ry + rh - S(42), rw - S(270), static_cast<float>(S(28)));
                g.DrawString(L"Test virtual desktop switching:", -1, &fontSub, hintRc, &sfLeft, &textSecondary);

                drawBannerBtn(btnTestPrevRect_, L"\u2190 Previous", hoverItemIdx_ == idx && hoverSubIndex_ == 0);
                drawBannerBtn(btnTestNextRect_, L"Next \u2192", hoverItemIdx_ == idx && hoverSubIndex_ == 1);
                continue;
            }

            if (item.kind == ItemKind::SectionTitle) {
                Gdiplus::RectF secRc(rx + S(2), ry, rw, rh);
                g.DrawString(item.title.c_str(), -1, &fontSection, secRc, &sfLeft, &textPrimary);
                continue;
            }

            if (item.kind == ItemKind::MonitorMap) {
                FillRoundedRect(g, cardBrush, rx, ry, rw, rh, cardRadius);
                DrawRoundedRect(g, cardBorderPen, rx, ry, rw, rh, cardRadius);

                const Gdiplus::SolidBrush& tB = item.isDisabled ? textDisabled : textPrimary;
                const Gdiplus::SolidBrush& sB = item.isDisabled ? textDisabled : textSecondary;

                Gdiplus::RectF mtRc(rx + S(18), ry + S(10), rw - S(124), static_cast<float>(S(20)));
                Gdiplus::RectF msRc(rx + S(18), ry + S(29), rw - S(124), static_cast<float>(S(16)));
                g.DrawString(L"Click a monitor: ON switches desktops \u2022 LOCKED keeps its windows fixed",
                             -1, &fontSub, mtRc, &sfLeft, &tB);
                g.DrawString(L"Locked monitors pin their windows across all desktops and ignore edge triggers",
                             -1, &fontSub, msRc, &sfLeft, &sB);

                // Refresh button
                {
                    bool refHover = (hoverItemIdx_ == idx && hoverSubIndex_ == -2);
                    float bx = static_cast<float>(btnRefreshMonitorsRect_.left);
                    float by = static_cast<float>(btnRefreshMonitorsRect_.top - scrollY_);
                    float bw = static_cast<float>(btnRefreshMonitorsRect_.right - btnRefreshMonitorsRect_.left);
                    float bh = static_cast<float>(btnRefreshMonitorsRect_.bottom - btnRefreshMonitorsRect_.top);
                    Gdiplus::SolidBrush btnB(ToGpColor(refHover ? palette_.buttonHoverBg : palette_.buttonBg));
                    Gdiplus::Pen btnP(ToGpColor(palette_.buttonBorder), 1.0f);
                    FillRoundedRect(g, btnB, bx, by, bw, bh, static_cast<float>(S(5)));
                    DrawRoundedRect(g, btnP, bx, by, bw, bh, static_cast<float>(S(5)));
                    Gdiplus::RectF tr(bx, by, bw, bh);
                    g.DrawString(L"Refresh", -1, &fontSub, tr, &sfCenter, &textPrimary);
                }

                // Draw proportional monitor tiles
                BYTE baseAlpha = item.isDisabled ? 110 : 255;
                for (int mi = 0; mi < static_cast<int>(monitors_.size()) &&
                                 mi < static_cast<int>(monitorTileRects_.size()); ++mi) {
                    const MonitorInfo& m = monitors_[mi];
                    const RECT& tr = monitorTileRects_[mi];
                    bool monOn = !settings_.IsMonitorDisabled(m.id);
                    bool tileHover = (!item.isDisabled && hoverItemIdx_ == idx && hoverSubIndex_ == mi);

                    float tx = static_cast<float>(tr.left);
                    float ty = static_cast<float>(tr.top - scrollY_);
                    float tw = static_cast<float>(tr.right - tr.left);
                    float th = static_cast<float>(tr.bottom - tr.top);
                    float tileR = static_cast<float>(S(6));

                    if (monOn) {
                        Gdiplus::SolidBrush fill(ToGpColor(
                            tileHover ? palette_.accentHover : palette_.accent, baseAlpha));
                        FillRoundedRect(g, fill, tx, ty, tw, th, tileR);
                        Gdiplus::Pen border(ToGpColor(palette_.textOnAccent, 70), 1.0f);
                        DrawRoundedRect(g, border, tx, ty, tw, th, tileR);
                    } else {
                        Gdiplus::SolidBrush fill(ToGpColor(
                            tileHover ? palette_.buttonHoverBg : palette_.buttonBg, baseAlpha));
                        Gdiplus::Pen border(ToGpColor(palette_.toggleOffTrack, baseAlpha), 1.4f);
                        FillRoundedRect(g, fill, tx, ty, tw, th, tileR);
                        DrawRoundedRect(g, border, tx, ty, tw, th, tileR);
                    }

                    Gdiplus::SolidBrush labelBrush(ToGpColor(
                        monOn ? palette_.textOnAccent : palette_.textSecondary, baseAlpha));

                    std::wostringstream numLabel;
                    numLabel << (mi + 1);
                    if (m.isPrimary) numLabel << L"\u2605";

                    if (th >= static_cast<float>(S(46))) {
                        Gdiplus::RectF numRc(tx + S(2), ty + S(4), tw - S(4), th * 0.52f);
                        g.DrawString(numLabel.str().c_str(), -1, &fontSection, numRc, &sfCenter, &labelBrush);

                        std::wstring stateLabel = monOn ? L"ON" : L"LOCKED";
                        Gdiplus::RectF stRc(tx + S(2), ty + th * 0.50f, tw - S(4), th * 0.42f);
                        g.DrawString(stateLabel.c_str(), -1, &fontBadge, stRc, &sfCenter, &labelBrush);
                    } else {
                        Gdiplus::RectF numRc(tx, ty, tw, th);
                        g.DrawString(numLabel.str().c_str(), -1, &fontValue, numRc, &sfCenter, &labelBrush);
                    }
                }
                continue;
            }

            if (item.kind == ItemKind::FooterActions) {
                auto drawActionBtn = [&](const RECT& r, const wchar_t* label, bool hovered) {
                    float bx = static_cast<float>(r.left);
                    float by = static_cast<float>(r.top - scrollY_);
                    float bw = static_cast<float>(r.right - r.left);
                    float bh = static_cast<float>(r.bottom - r.top);
                    Gdiplus::SolidBrush btnB(ToGpColor(hovered ? palette_.buttonHoverBg : palette_.buttonBg));
                    Gdiplus::Pen btnP(ToGpColor(palette_.buttonBorder), 1.0f);
                    FillRoundedRect(g, btnB, bx, by, bw, bh, static_cast<float>(S(6)));
                    DrawRoundedRect(g, btnP, bx, by, bw, bh, static_cast<float>(S(6)));
                    Gdiplus::RectF tr(bx, by, bw, bh);
                    g.DrawString(label, -1, &fontTitle, tr, &sfCenter, &textPrimary);
                };
                drawActionBtn(btnResetRect_, L"Reset Defaults", hoverItemIdx_ == idx && hoverSubIndex_ == 0);
                drawActionBtn(btnExitRect_, L"Quit App", hoverItemIdx_ == idx && hoverSubIndex_ == 1);

                Gdiplus::RectF noteRc(static_cast<float>(btnResetRect_.right + S(12)),
                                      static_cast<float>(btnResetRect_.top - scrollY_),
                                      static_cast<float>(btnExitRect_.left - btnResetRect_.right - S(24)),
                                      static_cast<float>(btnResetRect_.bottom - btnResetRect_.top));
                g.DrawString(L"Changes save automatically \u2022 Closing minimizes to tray",
                             -1, &fontSub, noteRc, &sfCenter, &textSecondary);
                continue;
            }

            // Card container
            bool isHovered = (hoverItemIdx_ == idx) && !item.isDisabled;
            FillRoundedRect(g, isHovered ? cardHoverBrush : cardBrush, rx, ry, rw, rh, cardRadius);
            DrawRoundedRect(g, cardBorderPen, rx, ry, rw, rh, cardRadius);

            const Gdiplus::SolidBrush& titleBrush = item.isDisabled ? textDisabled : textPrimary;
            const Gdiplus::SolidBrush& subBrush = item.isDisabled ? textDisabled : textSecondary;

            if (item.kind == ItemKind::Toggle) {
                Gdiplus::RectF tRc(rx + S(18), ry + S(11), rw - S(100), static_cast<float>(S(22)));
                Gdiplus::RectF sRc(rx + S(18), ry + S(33), rw - S(100), static_cast<float>(S(18)));
                g.DrawString(item.title.c_str(), -1, &fontTitle, tRc, &sfLeft, &titleBrush);
                g.DrawString(item.subtitle.c_str(), -1, &fontSub, sRc, &sfLeft, &subBrush);

                bool isOn = GetToggleValue(item);
                float tx = static_cast<float>(item.controlRect.left);
                float ty = static_cast<float>(item.controlRect.top - scrollY_);
                float tw = static_cast<float>(item.controlRect.right - item.controlRect.left);
                float th = static_cast<float>(item.controlRect.bottom - item.controlRect.top);
                float tr = th * 0.5f;

                BYTE alpha = item.isDisabled ? 110 : 255;
                if (isOn) {
                    Gdiplus::SolidBrush onFill(ToGpColor(palette_.accent, alpha));
                    FillRoundedRect(g, onFill, tx, ty, tw, th, tr);
                    float knobD = th - static_cast<float>(S(8));
                    float knobX = tx + tw - static_cast<float>(S(4)) - knobD;
                    float knobY = ty + static_cast<float>(S(4));
                    Gdiplus::SolidBrush knobB(ToGpColor(palette_.textOnAccent, alpha));
                    g.FillEllipse(&knobB, knobX, knobY, knobD, knobD);
                } else {
                    Gdiplus::SolidBrush offFill(ToGpColor(palette_.toggleOffFill, alpha));
                    Gdiplus::Pen offPen(ToGpColor(palette_.toggleOffTrack, alpha), 1.5f);
                    FillRoundedRect(g, offFill, tx, ty, tw, th, tr);
                    DrawRoundedRect(g, offPen, tx, ty, tw, th, tr);
                    float knobD = th - static_cast<float>(S(10));
                    float knobX = tx + static_cast<float>(S(5));
                    float knobY = ty + static_cast<float>(S(5));
                    Gdiplus::SolidBrush knobB(ToGpColor(palette_.toggleOffTrack, alpha));
                    g.FillEllipse(&knobB, knobX, knobY, knobD, knobD);
                }
            } else if (item.kind == ItemKind::Slider) {
                Gdiplus::RectF tRc(rx + S(18), ry + S(10), rw - S(116), static_cast<float>(S(22)));
                Gdiplus::RectF sRc(rx + S(18), ry + S(31), rw - S(116), static_cast<float>(S(18)));
                g.DrawString(item.title.c_str(), -1, &fontTitle, tRc, &sfLeft, &titleBrush);
                g.DrawString(item.subtitle.c_str(), -1, &fontSub, sRc, &sfLeft, &subBrush);

                int val = GetSliderValue(item.id);
                std::wostringstream valText;
                valText << val << L" " << item.unit;

                Gdiplus::RectF vRc(rx + rw - S(96), ry + S(12), static_cast<float>(S(78)), static_cast<float>(S(24)));
                Gdiplus::SolidBrush valBrush(ToGpColor(
                    item.isDisabled ? palette_.textSecondary : palette_.accent,
                    item.isDisabled ? 120 : 255));
                g.DrawString(valText.str().c_str(), -1, &fontValue, vRc, &sfRight, &valBrush);

                // Slider track
                float sx = static_cast<float>(item.controlRect.left);
                float sw = static_cast<float>(item.controlRect.right - item.controlRect.left);
                float cy = static_cast<float>((item.controlRect.top + item.controlRect.bottom) / 2 - scrollY_);
                float trackH = static_cast<float>(S(4));
                float ratio = (item.maxVal > item.minVal)
                                  ? static_cast<float>(val - item.minVal) / static_cast<float>(item.maxVal - item.minVal)
                                  : 0.0f;
                ratio = std::max(0.0f, std::min(1.0f, ratio));

                BYTE alpha = item.isDisabled ? 100 : 255;
                Gdiplus::SolidBrush trackBg(ToGpColor(palette_.sliderTrack, alpha));
                FillRoundedRect(g, trackBg, sx, cy - trackH * 0.5f, sw, trackH, trackH * 0.5f);

                float fillW = std::max(trackH, sw * ratio);
                Gdiplus::SolidBrush trackFill(ToGpColor(palette_.accent, alpha));
                FillRoundedRect(g, trackFill, sx, cy - trackH * 0.5f, fillW, trackH, trackH * 0.5f);

                // Fluent circular thumb
                float thumbX = sx + sw * ratio;
                float outerD = static_cast<float>(S(18));
                float innerD = static_cast<float>(
                    (draggingSliderIdx_ == idx || isHovered) ? S(11) : S(9));
                Gdiplus::SolidBrush thumbOuter(ToGpColor(palette_.cardBg, alpha));
                Gdiplus::Pen thumbBorder(ToGpColor(palette_.buttonBorder, alpha), 1.2f);
                Gdiplus::SolidBrush thumbInner(ToGpColor(palette_.accent, alpha));

                g.FillEllipse(&thumbOuter, thumbX - outerD * 0.5f, cy - outerD * 0.5f, outerD, outerD);
                g.DrawEllipse(&thumbBorder, thumbX - outerD * 0.5f, cy - outerD * 0.5f, outerD, outerD);
                g.FillEllipse(&thumbInner, thumbX - innerD * 0.5f, cy - innerD * 0.5f, innerD, innerD);
            } else if (item.kind == ItemKind::Segmented) {
                Gdiplus::RectF tRc(rx + S(18), ry + S(10), rw - S(36), static_cast<float>(S(22)));
                Gdiplus::RectF sRc(rx + S(18), ry + S(31), rw - S(36), static_cast<float>(S(18)));
                g.DrawString(item.title.c_str(), -1, &fontTitle, tRc, &sfLeft, &titleBrush);
                g.DrawString(item.subtitle.c_str(), -1, &fontSub, sRc, &sfLeft, &subBrush);

                int selected = GetSegmentedValue(item.id);
                int count = static_cast<int>(item.options.size());
                if (count > 0) {
                    float bx = static_cast<float>(item.controlRect.left);
                    float by = static_cast<float>(item.controlRect.top - scrollY_);
                    float bw = static_cast<float>(item.controlRect.right - item.controlRect.left);
                    float bh = static_cast<float>(item.controlRect.bottom - item.controlRect.top);
                    float gap = static_cast<float>(S(6));
                    float segW = (bw - gap * (count - 1)) / static_cast<float>(count);
                    BYTE alpha = item.isDisabled ? 110 : 255;

                    for (int optIdx = 0; optIdx < count; ++optIdx) {
                        float ox = bx + optIdx * (segW + gap);
                        bool isSel = (optIdx == selected);
                        bool isOptHover = (hoverItemIdx_ == idx && hoverSubIndex_ == optIdx && !item.isDisabled);
                        if (isSel) {
                            Gdiplus::SolidBrush selFill(ToGpColor(palette_.accent, alpha));
                            FillRoundedRect(g, selFill, ox, by, segW, bh, static_cast<float>(S(5)));
                            Gdiplus::SolidBrush selText(ToGpColor(palette_.textOnAccent, alpha));
                            Gdiplus::RectF orRc(ox, by, segW, bh);
                            g.DrawString(item.options[optIdx].c_str(), -1, &fontSub, orRc, &sfCenter, &selText);
                        } else {
                            Gdiplus::SolidBrush optBg(ToGpColor(
                                isOptHover ? palette_.buttonHoverBg : palette_.buttonBg, alpha));
                            Gdiplus::Pen optPen(ToGpColor(palette_.buttonBorder, alpha), 1.0f);
                            FillRoundedRect(g, optBg, ox, by, segW, bh, static_cast<float>(S(5)));
                            DrawRoundedRect(g, optPen, ox, by, segW, bh, static_cast<float>(S(5)));
                            Gdiplus::RectF orRc(ox, by, segW, bh);
                            g.DrawString(item.options[optIdx].c_str(), -1, &fontSub, orRc, &sfCenter, &titleBrush);
                        }
                    }
                }
            }
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

void SettingsWindow::HandleMouseMove(int x, int y) {
    int contentY = y + scrollY_;

    if (draggingSliderIdx_ >= 0 && draggingSliderIdx_ < static_cast<int>(items_.size())) {
        ApplySliderFromX(items_[draggingSliderIdx_], x);
        return;
    }

    int newHover = -1;
    int newSub = -1;

    for (int idx = 0; idx < static_cast<int>(items_.size()); ++idx) {
        const LayoutItem& item = items_[idx];
        if (!PtInRectXY(item.rect, x, contentY)) continue;

        newHover = idx;
        if (item.kind == ItemKind::HeaderBanner) {
            if (PtInRectXY(btnTestPrevRect_, x, contentY)) newSub = 0;
            else if (PtInRectXY(btnTestNextRect_, x, contentY)) newSub = 1;
        } else if (item.kind == ItemKind::MonitorMap) {
            if (PtInRectXY(btnRefreshMonitorsRect_, x, contentY)) {
                newSub = -2;
            } else if (!item.isDisabled) {
                for (int mi = 0; mi < static_cast<int>(monitorTileRects_.size()); ++mi) {
                    if (PtInRectXY(monitorTileRects_[mi], x, contentY)) {
                        newSub = mi;
                        break;
                    }
                }
            }
        } else if (item.kind == ItemKind::FooterActions) {
            if (PtInRectXY(btnResetRect_, x, contentY)) newSub = 0;
            else if (PtInRectXY(btnExitRect_, x, contentY)) newSub = 1;
        } else if (item.kind == ItemKind::Segmented && !item.isDisabled &&
                   PtInRectXY(item.controlRect, x, contentY)) {
            int count = static_cast<int>(item.options.size());
            if (count > 0) {
                int bw = item.controlRect.right - item.controlRect.left;
                int relX = x - item.controlRect.left;
                newSub = std::max(0, std::min(count - 1, (relX * count) / std::max(1, bw)));
            }
        }
        break;
    }

    if (newHover != hoverItemIdx_ || newSub != hoverSubIndex_) {
        hoverItemIdx_ = newHover;
        hoverSubIndex_ = newSub;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::HandleMouseDown(int x, int y) {
    int contentY = y + scrollY_;

    for (int idx = 0; idx < static_cast<int>(items_.size()); ++idx) {
        const LayoutItem& item = items_[idx];
        if (!PtInRectXY(item.rect, x, contentY)) continue;

        if (item.kind == ItemKind::HeaderBanner) {
            if (PtInRectXY(btnTestPrevRect_, x, contentY) && callbacks_.onTestSwitch) {
                callbacks_.onTestSwitch(SwitchDirection::Previous);
            } else if (PtInRectXY(btnTestNextRect_, x, contentY) && callbacks_.onTestSwitch) {
                callbacks_.onTestSwitch(SwitchDirection::Next);
            }
            return;
        }

        if (item.kind == ItemKind::MonitorMap) {
            if (PtInRectXY(btnRefreshMonitorsRect_, x, contentY)) {
                if (callbacks_.onRefreshMonitors) {
                    callbacks_.onRefreshMonitors();
                }
                return;
            }
            if (!item.isDisabled) {
                for (int mi = 0; mi < static_cast<int>(monitorTileRects_.size()); ++mi) {
                    if (PtInRectXY(monitorTileRects_[mi], x, contentY)) {
                        ToggleMonitorAt(mi);
                        return;
                    }
                }
            }
            return;
        }

        if (item.kind == ItemKind::FooterActions) {
            if (PtInRectXY(btnResetRect_, x, contentY)) {
                AppSettings defaults;
                defaults.startWithWindows = settings_.startWithWindows;
                settings_ = defaults;
                RebuildLayout();
                UpdateScrollbar();
                NotifyChanged();
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (PtInRectXY(btnExitRect_, x, contentY) && callbacks_.onRequestExit) {
                callbacks_.onRequestExit();
            }
            return;
        }

        if (item.isDisabled) return;

        if (item.kind == ItemKind::Toggle) {
            bool cur = GetToggleValue(item);
            SetToggleValue(item, !cur);
            RebuildLayout();
            UpdateScrollbar();
            NotifyChanged();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }

        if (item.kind == ItemKind::Slider) {
            RECT expanded = item.controlRect;
            expanded.left -= S(10);
            expanded.right += S(10);
            expanded.top -= S(6);
            expanded.bottom += S(6);
            if (PtInRectXY(expanded, x, contentY)) {
                draggingSliderIdx_ = idx;
                SetCapture(hwnd_);
                ApplySliderFromX(item, x);
            }
            return;
        }

        if (item.kind == ItemKind::Segmented && PtInRectXY(item.controlRect, x, contentY)) {
            int count = static_cast<int>(item.options.size());
            if (count > 0) {
                int bw = item.controlRect.right - item.controlRect.left;
                int relX = x - item.controlRect.left;
                int chosen = std::max(0, std::min(count - 1, (relX * count) / std::max(1, bw)));
                if (chosen != GetSegmentedValue(item.id)) {
                    SetSegmentedValue(item.id, chosen);
                    RebuildLayout();
                    UpdateScrollbar();
                    NotifyChanged();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return;
        }
    }
}

void SettingsWindow::HandleMouseUp() {
    if (draggingSliderIdx_ >= 0) {
        draggingSliderIdx_ = -1;
        ReleaseCapture();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::HandleMouseWheel(int delta) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    int maxScroll = std::max(0, contentHeight_ - viewH);

    int step = S(48);
    int newScroll = scrollY_ - (delta / WHEEL_DELTA) * step;
    newScroll = std::max(0, std::min(newScroll, maxScroll));
    if (newScroll != scrollY_) {
        scrollY_ = newScroll;
        SetScrollPos(hwnd_, SB_VERT, scrollY_, TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::ApplySliderFromX(const LayoutItem& item, int mouseX) {
    int trackW = std::max(1, static_cast<int>(item.controlRect.right - item.controlRect.left));
    float ratio = static_cast<float>(mouseX - item.controlRect.left) / static_cast<float>(trackW);
    ratio = std::max(0.0f, std::min(1.0f, ratio));

    float rawVal = static_cast<float>(item.minVal) + ratio * static_cast<float>(item.maxVal - item.minVal);
    int step = std::max(1, item.step);
    int snapped = item.minVal + static_cast<int>(std::round((rawVal - item.minVal) / step)) * step;
    snapped = std::max(item.minVal, std::min(item.maxVal, snapped));

    if (snapped != GetSliderValue(item.id)) {
        SetSliderValue(item.id, snapped);
        NotifyChanged();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::ToggleMonitorAt(int monitorIdx) {
    if (monitorIdx < 0 || monitorIdx >= static_cast<int>(monitors_.size())) {
        return;
    }
    const std::string& monId = monitors_[monitorIdx].id;
    bool currentlyDisabled = settings_.IsMonitorDisabled(monId);
    settings_.SetMonitorDisabled(monId, !currentlyDisabled);
    RebuildLayout();
    UpdateScrollbar();
    NotifyChanged();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::NotifyChanged() {
    settings_.Clamp();
    if (callbacks_.onSettingsChanged) {
        callbacks_.onSettingsChanged(settings_);
    }
}

bool SettingsWindow::GetToggleValue(const LayoutItem& item) const {
    switch (item.id) {
        case kIdEnabled: return settings_.enabled;
        case kIdEnableLeftEdge: return settings_.enableLeftEdge;
        case kIdEnableRightEdge: return settings_.enableRightEdge;
        case kIdMonitorToggle:
            if (item.monitorIndex >= 0 && item.monitorIndex < static_cast<int>(monitors_.size())) {
                return !settings_.IsMonitorDisabled(monitors_[item.monitorIndex].id);
            }
            return true;
        case kIdTouchpadEnabled: return settings_.touchpadEnabled;
        case kIdUseSeparateTouchpadDwell: return settings_.useSeparateTouchpadDwell;
        case kIdTouchpadEdgePush: return settings_.touchpadEdgePushEnabled;
        case kIdTouchpadSwipeGesture: return settings_.touchpadSwipeGestureEnabled;
        case kIdInvertTouchpadDirection: return settings_.invertTouchpadDirection;
        case kIdAllowSwitchOverRdp: return settings_.allowSwitchOverRemoteDesktop;
        case kIdShowEdgeIndicator: return settings_.showEdgeIndicator;
        case kIdPauseWhenButtonDown: return settings_.pauseWhenMouseButtonDown;
        case kIdPauseInFullscreen: return settings_.pauseInFullscreenApps;
        case kIdStartWithWindows: return settings_.startWithWindows;
        case kIdStartMinimized: return settings_.startMinimizedToTray;
        default: return false;
    }
}

void SettingsWindow::SetToggleValue(const LayoutItem& item, bool val) {
    switch (item.id) {
        case kIdEnabled: settings_.enabled = val; break;
        case kIdEnableLeftEdge: settings_.enableLeftEdge = val; break;
        case kIdEnableRightEdge: settings_.enableRightEdge = val; break;
        case kIdMonitorToggle:
            if (item.monitorIndex >= 0 && item.monitorIndex < static_cast<int>(monitors_.size())) {
                settings_.SetMonitorDisabled(monitors_[item.monitorIndex].id, !val);
            }
            break;
        case kIdTouchpadEnabled: settings_.touchpadEnabled = val; break;
        case kIdUseSeparateTouchpadDwell: settings_.useSeparateTouchpadDwell = val; break;
        case kIdTouchpadEdgePush: settings_.touchpadEdgePushEnabled = val; break;
        case kIdTouchpadSwipeGesture: settings_.touchpadSwipeGestureEnabled = val; break;
        case kIdInvertTouchpadDirection: settings_.invertTouchpadDirection = val; break;
        case kIdAllowSwitchOverRdp: settings_.allowSwitchOverRemoteDesktop = val; break;
        case kIdShowEdgeIndicator: settings_.showEdgeIndicator = val; break;
        case kIdPauseWhenButtonDown: settings_.pauseWhenMouseButtonDown = val; break;
        case kIdPauseInFullscreen: settings_.pauseInFullscreenApps = val; break;
        case kIdStartWithWindows: settings_.startWithWindows = val; break;
        case kIdStartMinimized: settings_.startMinimizedToTray = val; break;
        default: break;
    }
}

int SettingsWindow::GetSliderValue(int id) const {
    switch (id) {
        case kIdMouseDwell: return settings_.mouseDwellMs;
        case kIdCooldown: return settings_.cooldownMs;
        case kIdEdgeThreshold: return settings_.edgeThresholdPx;
        case kIdCornerDeadZone: return settings_.cornerDeadZonePx;
        case kIdBounceDistance: return settings_.bounceDistancePx;
        case kIdTouchpadDwell: return settings_.touchpadDwellMs;
        case kIdTouchpadPushThreshold: return settings_.touchpadPushThreshold;
        default: return 0;
    }
}

void SettingsWindow::SetSliderValue(int id, int val) {
    switch (id) {
        case kIdMouseDwell: settings_.mouseDwellMs = val; break;
        case kIdCooldown: settings_.cooldownMs = val; break;
        case kIdEdgeThreshold: settings_.edgeThresholdPx = val; break;
        case kIdCornerDeadZone: settings_.cornerDeadZonePx = val; break;
        case kIdBounceDistance: settings_.bounceDistancePx = val; break;
        case kIdTouchpadDwell: settings_.touchpadDwellMs = val; break;
        case kIdTouchpadPushThreshold: settings_.touchpadPushThreshold = val; break;
        default: break;
    }
}

int SettingsWindow::GetSegmentedValue(int id) const {
    switch (id) {
        case kIdAfterSwitch: return static_cast<int>(settings_.afterSwitch);
        case kIdTouchpadSwipeFingers: return (settings_.touchpadSwipeFingers == 4) ? 1 : 0;
        default: return 0;
    }
}

void SettingsWindow::SetSegmentedValue(int id, int val) {
    switch (id) {
        case kIdAfterSwitch:
            settings_.afterSwitch = static_cast<AfterSwitchBehavior>(val);
            break;
        case kIdTouchpadSwipeFingers:
            settings_.touchpadSwipeFingers = (val == 1) ? 4 : 3;
            break;
        default:
            break;
    }
}

}  // namespace edgedesktop::win32
