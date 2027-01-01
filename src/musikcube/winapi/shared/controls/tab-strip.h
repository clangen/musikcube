#pragma once
#include "animation/activity-sweep.h"
#include "animation/bitmap-slide.h"
#include "animation/animation.h"
#include <windows.h>
#include <chrono>
#include <optional>
#include <string>
#include <functional>
#include <vector>

namespace wtl {
    class ChildLayout;

    // Keep the strip alive for the lifetime of its tab control.
    class TabStrip {
    public:
        struct Item {
            std::wstring text;
            std::wstring icon;
            bool closable = false;
            bool muted = false;
            std::wstring activity;
            int activityKey = 0;
        };

        void Attach(HWND tabs, std::function<void(int)> close, std::function<void(int)> select,
            std::function<void(int, int)> move, std::function<void(int)> configure);
        void SetItems(std::vector<Item> items, int selected);
        void SetActivity(size_t index, std::wstring activity);
        void Invalidate();
        void SetMetrics(int zoomPercent, int paneEdge);
        bool FitItems();
        // Position the entire strip in frame coordinates. Bottom tabs face up
        // toward the content while labels and icons remain upright.
        void Arrange(ChildLayout& layout, HWND addButton, RECT area, bool bottom = false);
        void DrawAddButton(const DRAWITEMSTRUCT& item) const;

        // Continue the tab strip underneath adjacent toolbar buttons.
        RECT PaintBackground(HDC dc, const RECT& bounds) const;

    private:
        enum class Press { Tab, CloseButton, MiddleButton };

        static LRESULT CALLBACK Input(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
        int Scale(int logical) const;
        RECT CloseBounds(RECT tab) const;
        int Hit(POINT point, int offset) const;
        int DropTarget(POINT point) const;
        HWND Pager() const;
        int ButtonSize() const;
        int ButtonTop(int height) const;
        int PagerStart() const;
        RECT SlideBounds() const;
        int TabEnd() const;
        void UpdatePager() const;
        void SlidePage(int distance);
        std::optional<double> RequestFrame();
        void StopFrameTimer();
        void ScrollDuringDrag();
        int CloseAt(POINT point, int offset, Press gesture) const;

        HWND window = nullptr;
        std::vector<Item> items;
        ActivityPhases activityPhases;
        HANDLE frameTimer = nullptr;
        PTP_WAIT frameWait = nullptr;
        bool framePending = false;
        bool activityChanged = false;
        std::wstring tip;
        std::function<void(int)> close;
        std::function<void(int)> select;
        std::function<void(int, int)> move;
        std::function<void(int)> configure;
        int pressed = -1;
        int target = -1;
        POINT origin {}, pointer {};
        Press gesture = Press::Tab;
        bool dragging = false;
        BitmapSlide slide;
        std::chrono::steady_clock::time_point slideStart;
        int zoomPercent = 100;
        int paneEdge = 0;
        bool atBottom = false;
    };
}
