#pragma once
#include "child-layout.h"
#include "drawing/frame.h"
#include <functional>
#include <utility>
#include <vector>

namespace wtl {
    // The host owns the pane object and can reparent the children back into its
    // dock when it receives the close message. User data is borrowed by the HWND.
    struct FloatingPane {
        HWND owner = nullptr;
        int index = 0;
        UINT movingMessage = 0;
        UINT movedMessage = 0;
        UINT closeMessage = 0;
        HWND window = nullptr;
        HWND heading = nullptr;
        bool moving = false;
        Frame frame;

        static constexpr int HeaderHeight = 20;
        std::function<void()> dpiChanged;
        std::function<int(int)> scale;
        std::function<HFONT()> font;
        // An optional content height leaves only the side borders resizable.
        std::function<int(int)> clientHeight;
        std::function<SIZE()> minimumClient;
        std::function<void(ChildLayout&, int)> arrangeContent;
        // Supply the height when the first of two controls is already a heading.
        int fixedHeadingHeight = 0;

        // Position is relative to the owner's client area. Set the message IDs
        // first, then show the frame after updating the application's layout.
        bool Create(HWND parent, POINT position, const wchar_t* title, const std::vector<HWND>& controls,
            bool addHeading = true, int zoomPercent = 100);
        void Detach();
        static RECT VisibleBounds(const std::vector<HWND>& controls);
        SIZE ContentSize(int zoomPercent = 100) const;

        void Arrange(int width, int height);
        void RefreshLayout();

    private:
        SIZE initial {};
        std::vector<std::pair<HWND, RECT>> children;
        void AttachHeading();
        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
        static LRESULT CALLBACK HeadingInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    };
}
