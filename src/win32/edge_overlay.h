#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/edge_switch_engine.h"

namespace edgedesktop::win32 {

// Translucent, click-through Windows 11 edge progress pill rendered via UpdateLayeredWindow.
class EdgeOverlay {
public:
    EdgeOverlay() = default;
    ~EdgeOverlay();

    EdgeOverlay(const EdgeOverlay&) = delete;
    EdgeOverlay& operator=(const EdgeOverlay&) = delete;

    bool Initialize(HINSTANCE hInstance);
    void Shutdown();

    void Update(const OverlayState& state, COLORREF accentColor);
    void Hide();

private:
    void RenderToLayeredWindow(const OverlayState& state, COLORREF accentColor);

    HWND hwnd_ = nullptr;
    bool visible_ = false;
    OverlayState lastState_{};
};

}  // namespace edgedesktop::win32
