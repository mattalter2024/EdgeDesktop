#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/edge_switch_engine.h"
#include "core/monitor_geometry.h"
#include "core/settings.h"
#include "win32/win11_theme.h"

#include <functional>
#include <string>
#include <vector>

namespace edgedesktop::win32 {

class SettingsWindow {
public:
    struct Callbacks {
        std::function<void(const AppSettings&)> onSettingsChanged;
        std::function<void(SwitchDirection)> onTestSwitch;
        std::function<void()> onRefreshMonitors;
        std::function<void()> onRequestExit;
    };

    SettingsWindow() = default;
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    bool Initialize(HINSTANCE hInstance,
                    const AppSettings& initialSettings,
                    const std::vector<MonitorInfo>& monitors,
                    bool hasPrecisionTouchpad,
                    bool hasAnyTouchpad,
                    Callbacks callbacks);
    void Shutdown();

    void ShowAndFocus();
    void Hide();
    bool IsVisible() const;

    void UpdateSettings(const AppSettings& settings);
    void UpdateMonitors(const std::vector<MonitorInfo>& monitors);
    void UpdateHardwareStatus(bool hasPrecisionTouchpad, bool hasAnyTouchpad);
    void RefreshTheme();

private:
    enum class ItemKind {
        HeaderBanner,
        SectionTitle,
        MonitorMap,
        Toggle,
        Slider,
        Segmented,
        FooterActions
    };

    struct LayoutItem {
        ItemKind kind = ItemKind::Toggle;
        int id = 0;
        std::wstring title;
        std::wstring subtitle;

        // Slider params
        int minVal = 0;
        int maxVal = 100;
        int step = 1;
        std::wstring unit;

        // Segmented params
        std::vector<std::wstring> options;

        // Monitor toggle association (index into monitors_)
        int monitorIndex = -1;

        // Computed rect in content-space physical pixels (before scroll offset)
        RECT rect{};
        RECT controlRect{};
        bool isDisabled = false;
    };

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam);

    void RebuildLayout();
    void UpdateScrollbar();
    void Paint(HDC hdc);
    void HandleMouseMove(int x, int y);
    void HandleMouseDown(int x, int y);
    void HandleMouseUp();
    void HandleMouseWheel(int delta);
    void ApplySliderFromX(const LayoutItem& item, int mouseX);
    void ToggleMonitorAt(int monitorIdx);
    void NotifyChanged();

    bool GetToggleValue(const LayoutItem& item) const;
    void SetToggleValue(const LayoutItem& item, bool val);
    int GetSliderValue(int id) const;
    void SetSliderValue(int id, int val);
    int GetSegmentedValue(int id) const;
    void SetSegmentedValue(int id, int val);

    int S(int logicalPx) const { return ScaleDpi(logicalPx, dpi_); }

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON hIconBig_ = nullptr;
    HICON hIconSmall_ = nullptr;
    UINT dpi_ = 96;
    ULONG_PTR gdiplusToken_ = 0;

    ThemePalette palette_{};
    AppSettings settings_{};
    std::vector<MonitorInfo> monitors_;
    Callbacks callbacks_{};

    bool hasPrecisionTouchpad_ = false;
    bool hasAnyTouchpad_ = false;

    std::vector<LayoutItem> items_;
    int contentHeight_ = 0;
    int scrollY_ = 0;

    int hoverItemIdx_ = -1;
    int hoverSubIndex_ = -1;     // For segmented options / monitor map tiles / banner & footer buttons
    int draggingSliderIdx_ = -1;
    bool trackingMouseLeave_ = false;

    // Interactive rects for header, monitor map, & footer buttons (in content space)
    RECT btnTestPrevRect_{};
    RECT btnTestNextRect_{};
    RECT btnRefreshMonitorsRect_{};
    std::vector<RECT> monitorTileRects_;
    RECT btnResetRect_{};
    RECT btnExitRect_{};
};

}  // namespace edgedesktop::win32
