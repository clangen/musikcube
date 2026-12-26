#pragma once
#include "wtl-controls.h"
#include "controls/label.h"
#include "drawing/frame.h"
#include "panes.h"
#include "layout/window-placement.h"
#include "theme/theme.h"
#include <atlgdi.h>
#include <string>

class LayoutExample : public CWindowImpl<LayoutExample> {
public:
    DECLARE_WND_CLASS_EX(L"WtlLayoutExample", 0, -1)

    bool CancelDrag() { return this->panes.CancelDrag(); }

    void Open(HWND owner) {
        if (IsWindow()) {
            ShowWindow(IsIconic() ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(this->m_hWnd);
            return;
        }
        if (Create(owner, rcDefault, L"Nested linear layout", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)) {
            wtl::SizeInitialWindow(this->m_hWnd, { 760, 440 });
            wtl::CenterWindowInWorkArea(this->m_hWnd, owner);
            this->frame.Show(SW_SHOW);
        }
    }

    void RefreshTheme() {
        if (IsWindow()) {
            wtl::Theme::ApplyCaption(this->m_hWnd);
            RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
    }

private:
    int Scale(int value) const { return wtl::DisplayScale::For(this->m_hWnd).Pixels(value); }

    void Arrange() {
        using Box = wtl::LinearLayout;
        using Align = Box::Alignment;

        RECT area {};
        GetClientRect(&area);
        const int gap = Scale(10);
        constexpr int inset = 16;

        auto side = Box::Column(gap,
            {
                Box::Text(this->hint, Box::TextFlow::Wrap),
                Box::Control(this->sidebar).Flex(),
            });

        auto split = Box::Row(gap,
            {
                Box::Control(this->wide).Flex(2),
                Box::Control(this->narrow).Flex(),
            });

        const int tileHeight = Scale(60);
        auto alignment = Box::Row(gap,
            {
                Box::Control(this->top).Height(tileHeight).Align(Align::Start).Flex(),
                Box::Control(this->center).Height(tileHeight).Align(Align::Center).Flex(),
                Box::Control(this->bottom).Height(tileHeight).Align(Align::End).Flex(),
            });

        /* the footer gets its height from the measured caption plus padding. */
        auto footer = Box::Row(gap,
            {
                Box::Text(this->fit).Padding(Scale(20), Scale(22)),
                Box::Control(this->fill).Flex(),
            });

        RECT body {};
        auto page = Box::Column(gap, { Box::Region(body).Flex(), footer });
        page.Padding(Scale(inset), Scale(inset));

        wtl::ChildLayout layout(this->m_hWnd);
        page.Arrange(layout, area);
        this->panes.Arrange(layout, body, 310, 76, side, split, alignment);
        layout.Apply();
    }

    void SetFonts() {
        auto make = [&](CFont& font, int height, int weight) {
            CFont next;
            next.CreateFontW(-Scale(height), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            font.Attach(next.Detach());
        };
        make(this->title, 15, FW_SEMIBOLD);
        make(this->detail, 14, FW_NORMAL);
        for (HWND child = ::GetWindow(this->m_hWnd, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT)) {
            CWindow(child).SetFont(child == this->hint ? this->detail : this->title, FALSE);
        }
    }

    void Tile(CStatic& tile, const wchar_t* caption, COLORREF wtl::Theme::Palette::* background) {
        tile.Create(this->m_hWnd, rcDefault, caption, WS_CHILD | WS_VISIBLE);
        wtl::Label::Attach(tile, [this, caption, background](HWND, HDC dc, RECT bounds) {
            const auto& colors = wtl::Theme::Current();
            SetDCBrushColor(dc, colors.*background);
            FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            const bool selected = background == &wtl::Theme::Palette::selection;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, selected ? colors.selectionText : colors.foreground);
            const int middle = bounds.bottom / 2;
            RECT line = bounds;
            line.bottom = middle;
            const UINT format = DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
            SelectObject(dc, this->title);
            DrawTextW(dc, caption, -1, &line, format | DT_BOTTOM);
            line = bounds;
            line.top = middle + Scale(2);
            const auto size = std::to_wstring(bounds.right) + L" \u00d7 " + std::to_wstring(bounds.bottom);
            SelectObject(dc, this->detail);
            SetTextColor(dc, selected ? colors.selectionText : colors.mutedForeground);
            DrawTextW(dc, size.c_str(), -1, &line, format);
        });
    }

    LRESULT OnWindow(UINT message, WPARAM, LPARAM value, BOOL&) {
        using Colors = wtl::Theme::Palette;
        switch (message) {
            case WM_CREATE:
                if (!this->frame.Attach(this->m_hWnd) ||
                    !this->panes.Create(this->m_hWnd,
                        [this] {
                            Arrange();
                        }))
                {
                    return -1;
                }
                this->hint.Create(this->m_hWnd, rcDefault,
                    L"Drag the dividers to resize the panels. Sizes are in pixels.", WS_CHILD | WS_VISIBLE | SS_LEFT);
                wtl::Label::Attach(this->hint);
                Tile(this->sidebar, L"Sidebar", &Colors::surfaceAlt);
                Tile(this->wide, L"2 shares", &Colors::selection);
                Tile(this->narrow, L"1 share", &Colors::selection);
                Tile(this->top, L"Top", &Colors::controlHover);
                Tile(this->center, L"Center", &Colors::controlHover);
                Tile(this->bottom, L"Bottom", &Colors::controlHover);
                Tile(this->fit, L"Fits the caption", &Colors::surfaceAlt);
                Tile(this->fill, L"Remaining width", &Colors::surfaceAlt);
                SetFonts();
                wtl::Theme::ApplyCaption(this->m_hWnd);
                break;
            case WM_SIZE:
                if (this->fill.IsWindow() && !IsIconic()) {
                    Arrange();
                }
                break;
            case WM_DPICHANGED:
                SetFonts();
                wtl::ApplyDpiBounds(this->m_hWnd, value);
                break;
            case WM_GETMINMAXINFO:
                reinterpret_cast<MINMAXINFO*>(value)->ptMinTrackSize = { Scale(560), Scale(430) };
                break;
        }
        return 0;
    }

    wtl::Frame frame;
    DemoPanes panes { 150, 0.8 };
    CFont title;
    CFont detail;

    CStatic hint;
    CStatic sidebar;
    CStatic wide;
    CStatic narrow;
    CStatic top;
    CStatic center;
    CStatic bottom;
    CStatic fit;
    CStatic fill;

    // clang-format off
    BEGIN_MSG_MAP(LayoutExample)
        MESSAGE_HANDLER(WM_CREATE, OnWindow)
        MESSAGE_HANDLER(WM_SIZE, OnWindow)
        MESSAGE_HANDLER(WM_DPICHANGED, OnWindow)
        MESSAGE_HANDLER(WM_GETMINMAXINFO, OnWindow)
    END_MSG_MAP()
    // clang-format on
};
