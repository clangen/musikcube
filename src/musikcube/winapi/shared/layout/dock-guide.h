#pragma once
#include "dock-tree.h"
#include <functional>
#include <string_view>

namespace wtl {
    // All coordinates are client pixels. The host owns capture and the proposed
    // layout. The guide only hit-tests the targets and paints the result.
    class DockGuide {
    public:
        DockGuide() = default;
        ~DockGuide() { Hide(); }
        DockGuide(const DockGuide&) = delete;
        DockGuide& operator=(const DockGuide&) = delete;

        // Pass an empty pane to allow only frame targets. A pane edge is a
        // shortcut for its matching arrow. Return an empty rectangle to reject.
        using Preview = std::function<RECT(DockEdge edge, bool root)>;
        void Show(HWND frame, POINT pointer, std::wstring_view title, RECT pane, std::optional<DockEdge> edge,
            const Preview& preview, int zoomPercent = 100);

        // A fixed-height bar can dock at the top (true) or bottom (false)
        // of the usable area. Return no choice outside both target zones.
        std::optional<bool> ShowBar(
            HWND frame, POINT pointer, std::wstring_view title, RECT area, int height, int zoomPercent = 100);

        // Also call on cancellation or capture loss.
        void Hide();

    private:
        struct Targets {
            RECT client {};
            RECT bounds {};
            std::array<RECT, 8> arrows {};
            int active = -1;
        };
        void Present(HWND frame, POINT pointer, std::wstring_view title, const Targets& targets, int zoomPercent);
        HWND overlay = nullptr, label = nullptr;
        Targets last;
        std::wstring caption;
    };
}
