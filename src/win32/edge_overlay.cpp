#include "win32/edge_overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace edgedesktop::win32 {

namespace {

constexpr wchar_t kOverlayClassName[] = L"EdgeDesktop_OverlayWnd";

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Premultiplied BGRA pixel helper
inline uint32_t PremulBGRA(BYTE r, BYTE g, BYTE b, BYTE a) {
    uint32_t pr = (static_cast<uint32_t>(r) * a + 127) / 255;
    uint32_t pg = (static_cast<uint32_t>(g) * a + 127) / 255;
    uint32_t pb = (static_cast<uint32_t>(b) * a + 127) / 255;
    return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
}

// Signed distance to a rounded rectangle centered at (cx, cy) with half-extents (hx, hy) and corner radius r.
float RoundedRectSdf(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float dx = std::fabs(px - cx) - (hx - r);
    float dy = std::fabs(py - cy) - (hy - r);
    float outDist = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
    float inDist = std::min(std::max(dx, dy), 0.0f);
    return outDist + inDist - r;
}

}  // namespace

EdgeOverlay::~EdgeOverlay() {
    Shutdown();
}

bool EdgeOverlay::Initialize(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kOverlayClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        kOverlayClassName,
        L"",
        WS_POPUP,
        0, 0, 16, 160,
        nullptr, nullptr, hInstance, nullptr);

    return hwnd_ != nullptr;
}

void EdgeOverlay::Shutdown() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    visible_ = false;
}

void EdgeOverlay::Hide() {
    if (hwnd_ && visible_) {
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
}

void EdgeOverlay::Update(const OverlayState& state, COLORREF accentColor) {
    if (!hwnd_) return;

    if (!state.visible || state.rect.Width() <= 0 || state.rect.Height() <= 0) {
        Hide();
        return;
    }

    RenderToLayeredWindow(state, accentColor);
    if (!visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        visible_ = true;
    }
    lastState_ = state;
}

void EdgeOverlay::RenderToLayeredWindow(const OverlayState& state, COLORREF accentColor) {
    // Give extra horizontal padding for a soft glow halo
    constexpr int kGlowPad = 10;
    int width = state.rect.Width() + kGlowPad;
    int height = state.rect.Height();
    int winX = (state.edge == ScreenEdge::Left)
                   ? state.rect.left
                   : (state.rect.right - width);
    int winY = state.rect.top;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;  // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        if (memDc) DeleteDC(memDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, dib);
    auto* pixels = static_cast<uint32_t*>(bits);
    std::memset(pixels, 0, static_cast<size_t>(width) * static_cast<size_t>(height) * sizeof(uint32_t));

    float progress = std::max(0.0f, std::min(1.0f, state.progress));
    BYTE ar = GetRValue(accentColor);
    BYTE ag = GetGValue(accentColor);
    BYTE ab = GetBValue(accentColor);

    if (state.justSwitched) {
        // Blend accent toward bright white during switch pulse
        ar = static_cast<BYTE>(std::min(255, ar + 70));
        ag = static_cast<BYTE>(std::min(255, ag + 70));
        ab = static_cast<BYTE>(std::min(255, ab + 70));
    }

    // Pill bar position inside the layered bitmap
    float barW = 6.0f;
    float barCx = (state.edge == ScreenEdge::Left) ? 4.0f : (static_cast<float>(width) - 4.0f);
    float barCy = static_cast<float>(height) * 0.5f;
    float trackHy = static_cast<float>(height) * 0.5f - 4.0f;
    float fillHy = state.justSwitched
                       ? trackHy
                       : std::max(5.0f, trackHy * progress);

    float globalAlpha = state.justSwitched ? progress : 1.0f;

    for (int y = 0; y < height; ++y) {
        float py = static_cast<float>(y) + 0.5f;
        for (int x = 0; x < width; ++x) {
            float px = static_cast<float>(x) + 0.5f;

            // Soft glow around the active fill pill
            float fillSdf = RoundedRectSdf(px, py, barCx, barCy, barW * 0.5f, fillHy, 3.0f);
            float trackSdf = RoundedRectSdf(px, py, barCx, barCy, barW * 0.5f, trackHy, 3.0f);

            float outR = 0.0f, outG = 0.0f, outB = 0.0f, outA = 0.0f;

            // Subtle ambient glow
            if (fillSdf < 8.0f) {
                float glow = std::max(0.0f, 1.0f - std::max(0.0f, fillSdf) / 8.0f);
                glow = glow * glow * 0.35f * globalAlpha;
                outR = ar;
                outG = ag;
                outB = ab;
                outA = glow;
            }

            // Subtle frosted track background
            if (!state.justSwitched && trackSdf < 1.0f) {
                float cov = std::max(0.0f, std::min(1.0f, 0.5f - trackSdf));
                float ta = 0.28f * cov;
                if (ta > outA) {
                    outR = 235.0f;
                    outG = 235.0f;
                    outB = 235.0f;
                    outA = ta;
                }
            }

            // Crisp accent progress fill
            if (fillSdf < 1.0f) {
                float cov = std::max(0.0f, std::min(1.0f, 0.5f - fillSdf));
                float fa = 0.94f * cov * globalAlpha;
                outR = ar;
                outG = ag;
                outB = ab;
                outA = std::max(outA, fa);
            }

            if (outA > 0.002f) {
                BYTE alphaByte = static_cast<BYTE>(std::min(255.0f, outA * 255.0f));
                pixels[y * width + x] = PremulBGRA(
                    static_cast<BYTE>(outR),
                    static_cast<BYTE>(outG),
                    static_cast<BYTE>(outB),
                    alphaByte);
            }
        }
    }

    POINT dstPt{winX, winY};
    SIZE dstSize{width, height};
    POINT srcPt{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    SetWindowPos(hwnd_, HWND_TOPMOST, winX, winY, width, height,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    UpdateLayeredWindow(hwnd_, screenDc, &dstPt, &dstSize, memDc, &srcPt, 0, &bf, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

}  // namespace edgedesktop::win32
