#pragma once

#include <windows.h>
#include <functional>

namespace wtl {
    /* a child window that divides two panes. the host places the panes
    and the grip together in its normal layout pass. */
    class Splitter {
    public:
        enum class Direction { Columns, Rows };
        enum class Style { Grip, Plain };

        /* use logical pixels for a fixed leading pane or a fraction of
        the spare space for panes that should grow together. */
        static Splitter Fixed(Direction direction, int logicalPixels);
        static Splitter Proportional(Direction direction, double fraction);

        Splitter(const Splitter&) = delete;

        ~Splitter();

        Splitter& operator=(const Splitter&) = delete;

        /* keep the splitter alive until the parent closes. the callback
        runs on the UI thread when the user changes the position. */
        bool Create(HWND parent, const wchar_t* name, std::function<void()> arrange);
        void SetStyle(Style style);
        HWND Window() const { return this->window; }

        /* pass the space left for both panes after subtracting the grip.
        all three arguments and the result are in device pixels. */
        int Position(int available, int minimumBefore, int minimumAfter);
        bool CancelDrag();

    private:
        template<class Tree> friend class DockSplitters;
        enum class Sizing { Fixed, Proportional, External };

        /* the dock tree owns the split ratios. a plain grip forwards
        drag starts and keyboard steps to its layout. */
        Splitter();
        bool CreateGrip(
            HWND parent, const wchar_t* name, std::function<void(POINT)> beginDrag, std::function<void(int)> step);
        void SetDirection(Direction direction);

        Splitter(Direction direction, Sizing sizing, double initial);
        bool Attach(HWND parent, const wchar_t* name);

        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        int Coordinate(LPARAM position) const;
        void Move(int position);
        void Paint(HDC output);

        Direction direction;
        Style style = Style::Grip;
        Sizing sizing;
        double preferred;
        double original = 0;
        HWND window = nullptr;
        std::function<void()> arrange;
        std::function<void(POINT)> beginDrag;
        std::function<void(int)> step;
        int minimum = 0;
        int maximum = 0;
        int current = 0;
        int grabOffset = 0;
        bool dragging = false;
    };
}
