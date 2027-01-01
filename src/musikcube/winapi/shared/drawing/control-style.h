#pragma once
#include <windows.h>
#include "controls/sidebar.h"

namespace wtl {
    // Resolve the style at paint time. A pane can move to a different frame
    // or become opaque without recreating its controls.
    class ControlStyle {
    public:
        static const ControlStyle& For(HWND window);
        static const ControlStyle& Solid();

        struct Button {
            HICON icon;
            int size;
            bool enabled, hovered, highlighted, pressed, focused;
            COLORREF background;
        };
        virtual void DrawButton(HWND window, HDC dc, RECT bounds, const Button& button) const = 0;

        struct SidebarRow {
            SidebarMetrics metrics;
            bool heading, selected;
            double hoverOpacity;
            bool focused;
            double selectionOpacity = selected ? 1.0 : 0.0;
            SidebarContent content = SidebarContent::Label;
        };
        struct SidebarLayout {
            int headingLeft;
            COLORREF buttonBackground, textColor;
        };
        virtual int SidebarInset(int iconSize) const { return 0; }
        virtual COLORREF SearchBackground() const = 0;
        virtual void InsetSearchEditor(RECT& bounds, int iconSize) const = 0;
        virtual SidebarLayout DrawRow(HWND window, HDC dc, RECT bounds, const SidebarRow& row) const = 0;

        struct Slider {
            RECT channel, fill;
            int marker;
            bool vertical, focused;
        };
        virtual void DrawSlider(HWND window, HDC dc, const Slider& slider) const = 0;

        const int trackHeight, trackInset, trackBorder;

    protected:
        ControlStyle(int height, int inset, int border)
        : trackHeight(height)
        , trackInset(inset)
        , trackBorder(border) {}
        ~ControlStyle() = default;
    };
}
