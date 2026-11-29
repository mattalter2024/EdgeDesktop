#include "win32/tray_icon.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace edgedesktop::win32 {

namespace {

float RoundedBoxSdf(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float dx = std::fabs(px - cx) - (hx - r);
    float dy = std::fabs(py - cy) - (hy - r);
    float outDist = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
    float inDist = std::min(std::max(dx, dy), 0.0f);
    return outDist + inDist - r;
}

inline void AlphaBlendPixel(uint32_t& dst, BYTE sr, BYTE sg, BYTE sb, float sa) {
    if (sa <= 0.0f) return;
    sa = std::min(1.0f, sa);
    float da = static_cast<float>((dst >> 24) & 0xFF) / 255.0f;
    float dr = static_cast<float>((dst >> 16) & 0xFF);
    float dg = static_cast<float>((dst >> 8) & 0xFF);
    float db = static_cast<float>(dst & 0xFF);

    float outA = sa + da * (1.0f - sa);
    if (outA <= 0.0001f) {
        dst = 0;
        return;
    }
    float outR = (sr * sa + dr * da * (1.0f - sa)) / outA;
    float outG = (sg * sa + dg * da * (1.0f - sa)) / outA;
    float outB = (sb * sa + db * da * (1.0f - sa)) / outA;

    dst = (static_cast<uint32_t>(std::min(255.0f, outA * 255.0f)) << 24) |
          (static_cast<uint32_t>(std::min(255.0f, outR)) << 16) |
          (static_cast<uint32_t>(std::min(255.0f, outG)) << 8) |
          static_cast<uint32_t>(std::min(255.0f, outB));
}

}  // namespace

HICON CreateAppIcon(int sizePx, bool enabled, COLORREF accentColor) {
    int s = std::max(16, sizePx);

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = s;
    bi.bV5Height = -s;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi),
                                        DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);

    if (!colorBmp || !bits) {
        if (colorBmp) DeleteObject(colorBmp);
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    auto* px = static_cast<uint32_t*>(bits);
    std::memset(px, 0, static_cast<size_t>(s) * static_cast<size_t>(s) * sizeof(uint32_t));

    BYTE ar = enabled ? GetRValue(accentColor) : 130;
    BYTE ag = enabled ? GetGValue(accentColor) : 130;
    BYTE ab = enabled ? GetBValue(accentColor) : 130;

    float fs = static_cast<float>(s);
    for (int y = 0; y < s; ++y) {
        float py = (static_cast<float>(y) + 0.5f) / fs;
        for (int x = 0; x < s; ++x) {
            float pxn = (static_cast<float>(x) + 0.5f) / fs;
            uint32_t col = 0;

            // Rounded tile background
            float bgSdf = RoundedBoxSdf(pxn, py, 0.50f, 0.50f, 0.44f, 0.44f, 0.16f) * fs;
            if (bgSdf < 1.0f) {
                float cov = std::max(0.0f, std::min(1.0f, 0.5f - bgSdf));
                // Subtle vertical Fluent gradient
                float grad = 1.08f - py * 0.22f;
                BYTE br = static_cast<BYTE>(std::min(255.0f, ar * grad));
                BYTE bg = static_cast<BYTE>(std::min(255.0f, ag * grad));
                BYTE bb = static_cast<BYTE>(std::min(255.0f, ab * grad));
                AlphaBlendPixel(col, br, bg, bb, cov);
            }

            // Left virtual desktop pane (crisp white)
            float leftDesk = RoundedBoxSdf(pxn, py, 0.33f, 0.50f, 0.15f, 0.22f, 0.05f) * fs;
            if (leftDesk < 1.0f) {
                float cov = std::max(0.0f, std::min(1.0f, 0.5f - leftDesk));
                AlphaBlendPixel(col, 255, 255, 255, cov * 0.95f);
            }

            // Right virtual desktop pane (soft translucent white)
            float rightDesk = RoundedBoxSdf(pxn, py, 0.67f, 0.50f, 0.15f, 0.22f, 0.05f) * fs;
            if (rightDesk < 1.0f) {
                float cov = std::max(0.0f, std::min(1.0f, 0.5f - rightDesk));
                AlphaBlendPixel(col, 255, 255, 255, cov * 0.58f);
            }

            // Small vertical edge indicator pill on the center-right border
            float edgeBar = RoundedBoxSdf(pxn, py, 0.50f, 0.50f, 0.028f, 0.28f, 0.025f) * fs;
            if (edgeBar < 1.0f) {
                float cov = std::max(0.0f, std::min(1.0f, 0.5f - edgeBar));
                AlphaBlendPixel(col, 255, 255, 255, cov * 0.98f);
            }

            px[y * s + x] = col;
        }
    }

    HBITMAP maskBmp = CreateBitmap(s, s, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(colorBmp);
    DeleteObject(maskBmp);
    return hIcon ? hIcon : LoadIconW(nullptr, IDI_APPLICATION);
}

TrayIcon::~TrayIcon() {
    Shutdown();
}

bool TrayIcon::Initialize(HWND ownerHwnd, bool enabled, COLORREF accentColor, const std::wstring& tooltip) {
    ownerHwnd_ = ownerHwnd;
    enabled_ = enabled;
    accentColor_ = accentColor;
    tooltip_ = tooltip;

    if (hIcon_) {
        DestroyIcon(hIcon_);
    }
    hIcon_ = CreateAppIcon(32, enabled_, accentColor_);

    nid_ = {};
    nid_.cbSize = sizeof(NOTIFYICONDATAW);
    nid_.hWnd = ownerHwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid_.uCallbackMessage = WM_TRAYICON;
    nid_.hIcon = hIcon_;
    lstrcpynW(nid_.szTip, tooltip_.c_str(), ARRAYSIZE(nid_.szTip));

    added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    if (added_) {
        nid_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid_);
    }
    return added_;
}

void TrayIcon::Shutdown() {
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
    if (hIcon_) {
        DestroyIcon(hIcon_);
        hIcon_ = nullptr;
    }
}

void TrayIcon::UpdateState(bool enabled, COLORREF accentColor, const std::wstring& tooltip) {
    enabled_ = enabled;
    accentColor_ = accentColor;
    tooltip_ = tooltip;

    HICON newIcon = CreateAppIcon(32, enabled_, accentColor_);
    if (hIcon_) {
        DestroyIcon(hIcon_);
    }
    hIcon_ = newIcon;

    nid_.hIcon = hIcon_;
    nid_.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    lstrcpynW(nid_.szTip, tooltip_.c_str(), ARRAYSIZE(nid_.szTip));

    if (added_) {
        Shell_NotifyIconW(NIM_MODIFY, &nid_);
    }
}

void TrayIcon::ReaddAfterExplorerRestart() {
    if (!ownerHwnd_) return;
    added_ = false;
    Initialize(ownerHwnd_, enabled_, accentColor_, tooltip_);
}

void TrayIcon::ShowContextMenu(HWND ownerHwnd, bool enabled) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"Open EdgeDesktop Settings");
    SetMenuDefaultItem(menu, kCmdOpenSettings, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (enabled ? MF_CHECKED : MF_UNCHECKED),
                kCmdToggleEnabled, L"Enabled");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdSwitchPrev, L"Switch to Previous Desktop (Win+Ctrl+\x2190)");
    AppendMenuW(menu, MF_STRING, kCmdSwitchNext, L"Switch to Next Desktop (Win+Ctrl+\x2192)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit EdgeDesktop");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(ownerHwnd);
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, ownerHwnd, nullptr);
    PostMessageW(ownerHwnd, WM_NULL, 0, 0);

    DestroyMenu(menu);
}

}  // namespace edgedesktop::win32
