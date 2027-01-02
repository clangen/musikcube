#include "controls/icon-button.h"
#include "controls/label.h"
#include "controls/list-box.h"
#include "controls/sidebar.h"
#include "controls/slider.h"
#include "drawing/control-style.h"
#include "drawing/panel.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <memory>
#undef NDEBUG
#include <cassert>

namespace {
    constexpr COLORREF ink = RGB(3, 121, 243);

    void Fill(HDC dc, RECT bounds) {
        SetDCBrushColor(dc, ink);
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }

    struct Owner {
        int labels = 0;
        int commits = 0;
        int rows = 0;
        int screenRows = 0;
        int focusedRows = 0;
        bool sidebar = false;
        bool branches = false;
        UINT hoveredRow = UINT(-1);
        HDC lastRow = nullptr;
    };

    LRESULT CALLBACK OwnerInput(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        if (message == WM_HSCROLL && LOWORD(w) == TB_ENDTRACK) {
            ++reinterpret_cast<Owner*>(data)->commits;
        }
        if (message == WM_DRAWITEM) {
            auto& owner = *reinterpret_cast<Owner*>(data);
            auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l);
            if (item.CtlType == ODT_BUTTON) {
                wtl::IconButton::Draw(item, 16, true);
                return TRUE;
            }
            if (item.CtlType == ODT_LISTBOX) {
                if (owner.branches) {
                    SetDCBrushColor(item.hDC, static_cast<COLORREF>(item.itemData));
                    FillRect(item.hDC, &item.rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                    return TRUE;
                }
                if (owner.sidebar) {
                    return wtl::DrawSidebarItem(item, false, nullptr, nullptr, wtl::SidebarMetrics(16), false,
                        item.itemID == owner.hoveredRow, {}, wtl::SidebarButtonState::None);
                }
                ++owner.rows;
                if (GetObjectType(item.hDC) == OBJ_DC) {
                    ++owner.screenRows;
                }
                if (item.itemState & ODS_FOCUS) {
                    ++owner.focusedRows;
                }
                owner.lastRow = item.hDC;
            }
            if (item.CtlType == ODT_STATIC) {
                ++owner.labels;
            }
            Fill(item.hDC, item.rcItem);
            return TRUE;
        }
        return DefSubclassProc(window, message, w, l);
    }

    HWND Child(HWND parent, const wchar_t* type, DWORD style) {
        auto child = CreateWindowW(type, L"", WS_CHILD | WS_VISIBLE | style, 0, 0, 120, 32, parent, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(child);
        return child;
    }

    void CheckLabels(HWND parent, HDC dc, Owner& owner) {
        // A text change must not flash the native caption over the custom drawing.
        const auto label = Child(parent, L"STATIC", SS_CENTERIMAGE);
        int calls = 0;
        auto state = std::make_shared<int>();
        assert(wtl::Label::Attach(label, [state, &calls](HWND, HDC target, RECT bounds) {
            ++calls;
            Fill(target, bounds);
        }));
        assert(!wtl::Label::Attach(label));
        assert(SetWindowTextW(label, L"updated"));
        assert(!calls && GetWindowTextLengthW(label) == 7);
        SendMessageW(label, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(calls == 1 && GetPixel(dc, 10, 10) == ink);
        DestroyWindow(label);
        assert(state.use_count() == 1);

        // A right-aligned readout must erase the old digits and preserve its
        // alignment even when a shorter value arrives during a resize.
        const auto plain = Child(parent, L"STATIC", SS_RIGHT | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS);
        assert(wtl::Label::Attach(plain));
        SendMessageW(plain, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        for (const auto* caption : { L"12:34", L"0:01" }) {
            assert(SetWindowTextW(plain, caption));
            SendMessageW(plain, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
            bool drawn = false;
            for (int y = 0; y < 32; ++y) {
                for (int x = 0; x < 120; ++x) {
                    if (GetPixel(dc, x, y) != wtl::Theme::Current().background) {
                        assert(x >= 60);
                        drawn = true;
                    }
                }
            }
            assert(drawn);
        }
        DestroyWindow(plain);

        // Existing owner-draw handlers still render the latest text for previews.
        const auto readout = Child(parent, L"STATIC", SS_OWNERDRAW);
        assert(wtl::Label::Attach(readout));
        owner.labels = 0;
        assert(SetWindowTextW(readout, L"0:04"));
        assert(owner.labels == 0 && GetWindowTextLengthW(readout) == 4);
        SendMessageW(readout, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(owner.labels == 1 && GetPixel(dc, 2, 2) == ink);
        DestroyWindow(readout);
    }

    void CheckListBox(HWND parent, HDC dc, Owner& owner) {
        const auto list = Child(parent, L"LISTBOX", LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT);
        assert(!wtl::Label::Attach(list));
        assert(wtl::ListBox::Attach(list));
        SendMessageW(list, LB_SETITEMHEIGHT, 0, 16);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"First"));

        // Offscreen drawing can finish immediately. Selection on screen
        // must wait until the owner has received its change notification.
        DRAWITEMSTRUCT item {};
        item.CtlType = ODT_LISTBOX;
        item.hwndItem = list;
        item.hDC = dc;
        item.rcItem = { 0, 0, 120, 16 };
        owner.rows = 0;
        SendMessageW(parent, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&item));
        assert(owner.rows == 1 && owner.lastRow != dc);

        item.hDC = GetDC(list);
        ValidateRect(list, nullptr);
        SendMessageW(parent, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&item));
        assert(owner.rows == 1 && GetUpdateRect(list, nullptr, FALSE));
        ReleaseDC(list, item.hDC);
        item.hDC = dc;

        assert(SetPropW(parent, wtl::BackdropProperty, parent));
        ValidateRect(list, nullptr);
        SendMessageW(parent, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&item));
        assert(owner.rows == 1 && GetUpdateRect(list, nullptr, FALSE));
        SendMessageW(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(owner.rows > 1 && owner.lastRow != dc && GetPixel(dc, 4, 4) == ink);

        // Painting a different row must never redraw the focused row on
        // screen. The owner still needs the keyboard cue in the bitmap.
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Second"));
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        SetFocus(list);
        assert(GetFocus() == list);
        SendMessageW(list, WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        owner.screenRows = owner.focusedRows = 0;
        SendMessageW(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(!owner.screenRows && owner.focusedRows == 1);

        RECT second { 0, 16, 120, 32 };
        RedrawWindow(list, &second, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        assert(!owner.screenRows);
        RemovePropW(parent, wtl::BackdropProperty);
        DestroyWindow(list);
    }

    // Drive just this control's timers. Check the first frame too, since
    // Windows can disable motion and paint the final state immediately.
    template<typename Paint, typename Finished> void AnimateUntil(HWND list, Paint paint, Finished finished) {
        while (!finished()) {
            MSG message {};
            assert(GetMessageW(&message, list, WM_TIMER, WM_TIMER) > 0);
            DispatchMessageW(&message);
            paint();
        }
    }

    void CheckSidebar(HWND parent, HDC dc, Owner& owner) {
        for (auto style : { LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS, LBS_OWNERDRAWFIXED }) {
            const auto unsupported = Child(parent, L"LISTBOX", style);
            assert(!wtl::AttachSidebar(unsupported));
            DestroyWindow(unsupported);
        }
        owner.sidebar = true;
        const HWND list = Child(parent, L"LISTBOX", LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT);
        assert(wtl::AttachSidebar(list));
        assert(!wtl::AttachSidebar(list));
        assert(SetPropW(parent, wtl::BackdropProperty, parent));
        SendMessageW(list, LB_SETITEMHEIGHT, 0, 16);
        for (int i = 0; i < 3; ++i) {
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
        }
        auto snapshot = [&] {
            SendMessageW(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        };
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        snapshot();
        const auto fill = GetPixel(dc, 60, 8);
        const auto background = GetPixel(dc, 60, 24);
        assert(fill != background);
        owner.hoveredRow = 1;
        snapshot();
        // A row without buttons also fades. Click while the hover is
        // visible to exercise the handoff to the selection highlight.
        AnimateUntil(list, snapshot, [&] {
            return GetPixel(dc, 60, 24) != background;
        });
        const auto hover = GetPixel(dc, 60, 24);
        assert(hover != background && hover != fill);

        // Keep the pointer over the destination and hold the mouse button.
        // Both rows should be fading before release, even with hover active.
        BOOL motion = FALSE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
        SetCapture(list);
        SendMessageW(list, LB_SETCURSEL, 1, 0);
        snapshot();
        if (motion) {
            assert(GetPixel(dc, 60, 8) == fill && GetPixel(dc, 60, 24) == hover);
        }
        bool crossfaded = false;
        AnimateUntil(list, snapshot, [&] {
            const auto oldRow = GetPixel(dc, 60, 8);
            const auto newRow = GetPixel(dc, 60, 24);
            crossfaded |= oldRow != background && oldRow != fill && newRow != hover && newRow != fill;
            return oldRow == background && newRow == fill;
        });
        ReleaseCapture();
        assert(!motion || crossfaded);
        assert(GetPixel(dc, 60, 8) == background && GetPixel(dc, 60, 24) == fill);
        owner.hoveredRow = UINT(-1);
        snapshot();
        assert(GetPixel(dc, 60, 24) == fill);

        // Scrolling moves the selection with its row, without another fade.
        SendMessageW(list, LB_SETTOPINDEX, 1, 0);
        snapshot();
        assert(GetPixel(dc, 60, 8) == fill);
        SendMessageW(list, LB_SETCURSEL, 2, 0);
        snapshot();
        // Entering search clears the selection even during a fade.
        SendMessageW(list, LB_SETCURSEL, -1, 0);
        snapshot();
        assert(GetPixel(dc, 60, 8) == background && GetPixel(dc, 60, 24) == background);
        RemovePropW(parent, wtl::BackdropProperty);
        DestroyWindow(list);
        owner.sidebar = false;
    }

    void CheckHoverFade(HWND parent, HDC dc, bool selected) {
        const HWND list = Child(parent, L"LISTBOX", LBS_OWNERDRAWFIXED | LBS_HASSTRINGS);
        SendMessageW(list, LB_SETITEMHEIGHT, 0, 24);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
        DRAWITEMSTRUCT row {};
        row.hwndItem = list;
        row.hDC = dc;
        row.rcItem = { 0, 0, 120, 24 };
        row.itemState = selected ? ODS_SELECTED : 0;
        bool hovered = false;
        auto render = [&] {
            wtl::DrawSidebarItem(row, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, hovered,
                { wtl::SidebarChevron::Collapsed, wtl::SidebarAction::AddOnHover },
                hovered ? wtl::SidebarButtonState::ActionHover : wtl::SidebarButtonState::None);
            if (selected) {
                assert(GetPixel(dc, 60, 12) == wtl::Theme::Current().surface);
            }
            return GetPixel(dc, selected ? 82 : 60, 12);
        };
        // The unattached control paints the two endpoints immediately.
        const auto hidden = render();
        hovered = true;
        const auto visible = render();
        assert(visible != hidden && wtl::AttachSidebar(list));
        hovered = false;
        assert(render() == hidden);
        BOOL motion = FALSE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
        for (bool enter : { true, false }) {
            hovered = enter;
            const auto finish = enter ? visible : hidden;
            auto color = render();
            bool intermediate = false;
            AnimateUntil(
                list,
                [&] {
                    color = render();
                    if (!intermediate && color != hidden && color != visible) {
                        // Reversing before the next tick must preserve the visible color.
                        intermediate = true;
                        hovered = !enter;
                        assert(render() == color);
                        hovered = enter;
                        assert(render() == color);
                    }
                },
                [&] {
                    return color == finish;
                });
            assert(color == finish && (!motion || intermediate));
        }
        DestroyWindow(list);
    }

    LRESULT CALLBACK SidebarHover(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
        if (message == WM_MOUSEMOVE) {
            SendMessageW(list, LB_ITEMFROMPOINT, 0, l);
        }
        return DefSubclassProc(list, message, w, l);
    }

    void CheckBranches(HWND parent, HDC dc, Owner& owner) {
        owner.branches = true;
        const auto list =
            Child(parent, L"LISTBOX", LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
        assert(SetWindowSubclass(list, SidebarHover, 1, 0));
        assert(wtl::AttachSidebar(list));
        SendMessageW(list, LB_SETITEMHEIGHT, 0, 8);
        auto insert = [&](int row, COLORREF color) {
            assert(SendMessageW(list, LB_INSERTSTRING, row, reinterpret_cast<LPARAM>(L"")) == row);
            assert(SendMessageW(list, LB_SETITEMDATA, row, color) != LB_ERR);
        };
        auto paint = [&] {
            SendMessageW(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        };
        constexpr auto first = RGB(12, 33, 60);
        constexpr auto child = RGB(98, 50, 10);
        constexpr auto last = RGB(71, 88, 29);
        insert(0, first);
        insert(1, last);
        BOOL motion = FALSE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);

        // The native list is final immediately. Its first paint should still
        // show the row below the branch in its previous position.
        wtl::BeginSidebarRows(list, 0, 0, 1, 1);
        insert(1, child);
        wtl::AnimateSidebarRows(list);
        paint();
        assert(GetPixel(dc, 20, 4) == first && GetPixel(dc, 20, 12) == (motion ? last : child));
        bool clipped = false;
        AnimateUntil(list, paint, [&] {
            clipped |= GetPixel(dc, 20, 8) == child && GetPixel(dc, 20, 15) == last;
            return GetPixel(dc, 20, 15) == child;
        });
        assert(!motion || clipped);
        assert(GetPixel(dc, 20, 12) == child && GetPixel(dc, 20, 20) == last);

        // Change branches in both directions. A hit test mid-transition
        // commits the new positions even when the total count is unchanged.
        wtl::BeginSidebarRows(list, 1, 1, 2, 1);
        SendMessageW(list, LB_DELETESTRING, 1, 0);
        insert(2, child);
        wtl::AnimateSidebarRows(list);
        // A source opens on button-down. Small movements before release
        // are hover updates, even though Windows still reports MK_LBUTTON.
        SendMessageW(list, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(20, 12));
        SendMessageW(list, WM_MOUSEMOVE, 0, MAKELPARAM(20, 12));
        paint();
        if (motion) {
            assert(GetPixel(dc, 20, 12) == child);
            assert(GetPixel(dc, 20, 20) == last);
        }
        assert(LOWORD(SendMessageW(list, LB_ITEMFROMPOINT, 0, MAKELPARAM(20, 12))) == 1);
        paint();
        assert(GetPixel(dc, 20, 12) == last && GetPixel(dc, 20, 20) == child);
        wtl::BeginSidebarRows(list, 2, 1, 1, 1);
        SendMessageW(list, LB_DELETESTRING, 2, 0);
        insert(1, child);
        wtl::AnimateSidebarRows(list);
        paint();
        assert(GetPixel(dc, 20, 12) == (motion ? last : child));
        SendMessageW(list, LB_SETTOPINDEX, 0, 0);
        paint();
        assert(GetPixel(dc, 20, 12) == child && GetPixel(dc, 20, 20) == last);
        // A third row adds a scrollbar. Reverse immediately, before the
        // opening animation has painted any children to the live window.
        SendMessageW(list, LB_DELETESTRING, 1, 0);
        MoveWindow(list, 0, 0, 120, 16, FALSE);
        wtl::BeginSidebarRows(list, 0, 0, 1, 1);
        insert(1, child);
        wtl::AnimateSidebarRows(list);
        paint();
        assert(GetPixel(dc, 20, 12) == (motion ? last : child));
        wtl::BeginSidebarRows(list, 1, 1, 0, 0);
        SendMessageW(list, LB_DELETESTRING, 1, 0);
        wtl::AnimateSidebarRows(list);
        paint();
        assert(GetPixel(dc, 20, 12) == (motion ? child : last));
        DestroyWindow(list);
        owner.branches = false;
    }

    void CheckToolbar(HWND parent, HDC dc, Owner& owner) {
        const auto button = Child(parent, WC_BUTTONW, BS_OWNERDRAW | BS_ICON);
        assert(wtl::IconButton::Attach(button));
        assert(!wtl::Slider::Attach(button));
        SendMessageW(button, BM_SETIMAGE, IMAGE_ICON, reinterpret_cast<LPARAM>(LoadIconW(nullptr, IDI_APPLICATION)));
        SendMessageW(button, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(GetPixel(dc, 4, 4) == wtl::Theme::Current().controlPressed);
        wtl::Theme::SetMode(wtl::Theme::Mode::Light);
        SendMessageW(button, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(GetPixel(dc, 0, 16) == wtl::Theme::Current().border);
        assert(GetPixel(dc, 1, 16) == wtl::Theme::Current().controlPressed);
        wtl::Theme::SetMode(wtl::Theme::Mode::Dark);
        DestroyWindow(button);

        // A slider's minimum need not be zero. Clicking its left edge should
        // choose the minimum and drawing the midpoint should fill half the bar.
        const auto slider = Child(parent, TRACKBAR_CLASSW, TBS_NOTICKS);
        assert(wtl::Slider::Attach(slider));
        assert(!wtl::IconButton::Attach(slider));
        SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELONG(-50, 50));
        SendMessageW(slider, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 16));
        SendMessageW(slider, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(50, 16));
        assert(owner.commits == 0 && wtl::Slider::Tracking(slider));
        SendMessageW(slider, WM_LBUTTONUP, 0, MAKELPARAM(0, 16));
        assert(owner.commits == 1);
        assert(SendMessageW(slider, TBM_GETPOS, 0, 0) == -50);
        assert(!wtl::Slider::Tracking(slider));

        SendMessageW(slider, WM_KEYDOWN, VK_RIGHT, 0);
        assert(wtl::Slider::Tracking(slider));
        SendMessageW(slider, WM_KEYUP, VK_RIGHT, 0);
        assert(owner.commits == 2);
        assert(!wtl::Slider::Tracking(slider));

        SendMessageW(slider, TBM_SETPOS, TRUE, 0);
        NMCUSTOMDRAW draw {};
        draw.hdr.hwndFrom = slider;
        draw.dwDrawStage = CDDS_PREPAINT;
        draw.hdc = dc;
        assert(wtl::Slider::Draw(draw) == CDRF_SKIPDEFAULT);
        assert(GetPixel(dc, 25, 16) == wtl::Theme::Current().accent);
        assert(GetPixel(dc, 95, 16) == wtl::Theme::Current().background);
        DestroyWindow(slider);
    }

    void CheckTabButton(HWND parent, HDC target) {
        /* the light palette gives the tab strip and the main panel different tints. */
        wtl::Theme::SetMode(wtl::Theme::Mode::Light);
        const auto button = Child(parent, WC_BUTTONW, BS_OWNERDRAW | BS_ICON);
        MoveWindow(button, 0, 0, 26, 26, FALSE);
        assert(wtl::IconButton::Attach(button, wtl::IconButton::Surface::TabStrip));
        const auto hit = [&](int x, int y) {
            POINT point { x, y };
            ClientToScreen(button, &point);
            return SendMessageW(button, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
        };

        RECT bounds { 0, 0, 32, 26 };
        HDC dc = nullptr;
        BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP | BPPF_ERASE };
        auto buffer = BeginBufferedPaint(target, &bounds, BPBF_TOPDOWNDIB, &params, &dc);
        assert(buffer && dc);
        const auto& colors = wtl::Theme::Current();
        assert(SetPropW(parent, wtl::BackdropProperty, parent));
        wtl::FillPanel(parent, dc, bounds, colors.tabStrip);
        SendMessageW(button, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        const auto strip = GetPixel(dc, 30, 0);
        for (int x : { 0, 25 }) {
            for (int y : { 0, 25 }) {
                assert(GetPixel(dc, x, y) == strip);
                assert(hit(x, y) == HTTRANSPARENT);
            }
        }
        assert(GetPixel(dc, 13, 3) != strip);
        assert(hit(13, 3) == HTCLIENT);

        RemovePropW(parent, wtl::BackdropProperty);
        SendMessageW(button, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(GetPixel(dc, 0, 0) == colors.border);
        assert(hit(0, 0) == HTCLIENT);
        EndBufferedPaint(buffer, FALSE);
        DestroyWindow(button);
        wtl::Theme::SetMode(wtl::Theme::Mode::Dark);
    }

    void CheckAcrylicControls(HWND parent, HDC target) {
        // Inspect the actual premultiplied pixels even on a desktop with transparency disabled.
        assert(SetPropW(parent, wtl::BackdropProperty, parent));
        RECT bounds { 0, 0, 120, 32 };
        RECT canvas { 0, 0, 120, 120 };
        HDC dc = nullptr;
        BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP | BPPF_ERASE };
        auto buffer = BeginBufferedPaint(target, &canvas, BPBF_TOPDOWNDIB, &params, &dc);
        RGBQUAD* pixels = nullptr;
        int stride = 0;
        assert(buffer && SUCCEEDED(GetBufferedPaintBits(buffer, &pixels, &stride)));
        auto alpha = [&](int x, int y) {
            return pixels[y * stride + x].rgbReserved;
        };

        // The selected source has a stronger tint than a pressed button.
        const auto button = Child(parent, WC_BUTTONW, BS_OWNERDRAW | BS_ICON);
        assert(wtl::IconButton::Attach(button));
        SendMessageW(button, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        GdiFlush();
        const auto base = alpha(0, 0);
        const auto pressed = alpha(30, 16);
        assert(base > 0 && pressed > base && pressed < 255);
        const auto list = Child(parent, WC_LISTBOXW, LBS_OWNERDRAWFIXED | LBS_HASSTRINGS);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
        DRAWITEMSTRUCT row { ODT_LISTBOX, 0, 0, ODA_DRAWENTIRE, ODS_SELECTED | ODS_FOCUS, list, dc, bounds, 0 };
        wtl::DrawSidebarItem(
            row, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, false, {}, wtl::SidebarButtonState::None);
        GdiFlush();
        assert(alpha(0, 16) == base && alpha(30, 16) > pressed && alpha(30, 16) < 255);
        // Focus must not add a stroke or shadow to the pill.
        assert(alpha(60, 0) == base && alpha(60, 31) == base);
        assert(alpha(60, 1) == alpha(60, 16));

        // The acrylic pill follows the child, while the solid selection
        // stripe stays on the same rail for every level.
        const wtl::SidebarMetrics child(16, true);
        const auto& rowStyle = wtl::ControlStyle::For(list);
        rowStyle.DrawRow(list, dc, bounds, { child, false, true, 0, false });
        GdiFlush();
        assert(alpha(12, 16) == base && alpha(22, 16) > pressed && alpha(60, 16) > pressed);
        wtl::ControlStyle::Solid().DrawRow(list, dc, bounds, { child, false, true, 0, false });
        assert(GetPixel(dc, 2, 16) == wtl::Theme::Current().accent);
        assert(GetPixel(dc, 16, 16) == wtl::Theme::Current().surface);
        rowStyle.DrawRow(list, dc, bounds, { wtl::SidebarMetrics(16), false, true, 0, false });
        GdiFlush();

        // Hovering a selected row must leave its color and transparency unchanged.
        const auto& style = wtl::ControlStyle::For(list);
        const auto checkSelectedHover = [&] {
            const auto color = GetPixel(dc, 60, 16);
            const auto opacity = alpha(60, 16);
            const auto layout = style.DrawRow(list, dc, bounds, { wtl::SidebarMetrics(16), false, true, 1.0, true });
            const auto expected = wtl::Theme::IsDark() ? RGB(250, 250, 250) : wtl::Theme::Current().foreground;
            assert(layout.textColor == expected);
            GdiFlush();
            assert(GetPixel(dc, 60, 16) == color && alpha(60, 16) == opacity);
            assert(GetPixel(dc, 6, 16) == color && alpha(6, 16) == opacity);
        };
        checkSelectedHover();

        // The pill fades uniformly without changing position.
        const auto full = alpha(60, 16);
        assert(alpha(9, 16) == full && alpha(113, 16) == full);
        assert(alpha(5, 1) == base && alpha(115, 16) == base);
        for (bool selectedRow : { false, true }) {
            style.DrawRow(list, dc, bounds, { wtl::SidebarMetrics(16), false, selectedRow, 0.0, false, 0.5 });
            GdiFlush();
            const auto half = alpha(60, 16);
            assert(half > base && half < full);
            assert(alpha(6, 16) == half);
            assert(alpha(6, 6) <= half && alpha(6, 26) <= half);
            assert(alpha(9, 16) == half && alpha(113, 16) == half);
            assert(alpha(5, 1) == base && alpha(115, 16) == base);
        }

        /* hover follows the selection outline and stays visible as selection fades in. */
        const auto fading = alpha(60, 16);
        const auto layout = style.DrawRow(list, dc, bounds, { wtl::SidebarMetrics(16), false, false, 1.0, false });
        assert(layout.textColor == wtl::Theme::Current().foreground);
        GdiFlush();
        const auto hover = alpha(60, 16);
        assert(hover > base && hover < fading);
        assert(alpha(60, 0) == base && alpha(60, 1) == hover);
        assert(alpha(60, 30) == hover && alpha(60, 31) == base);
        assert(alpha(6, 2) == base && alpha(6, 16) == hover);
        style.DrawRow(list, dc, bounds, { wtl::SidebarMetrics(16), false, false, 0.5, false });
        GdiFlush();
        assert(alpha(60, 16) > base && alpha(60, 16) < hover);
        style.DrawRow(list, dc, bounds, { wtl::SidebarMetrics(16), false, true, 1.0, false, 0.5 });
        GdiFlush();
        assert(alpha(60, 16) > hover && alpha(60, 16) > fading);

        // Editing and accepting use the same bounds. Only the fill changes on Enter.
        const auto checkSearch = [&] {
            wtl::DrawSidebarItem(row, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, true, {},
                wtl::SidebarButtonState::None, wtl::SidebarContent::SearchEditor);
            GdiFlush();
            assert(alpha(60, 16) == 255 && alpha(60, 1) == 255 && alpha(60, 0) == base);
            assert(alpha(6, 2) == base && alpha(6, 16) == 255);
            assert(GetPixel(dc, 60, 16) == style.SearchBackground());
            for (bool selected : { false, true }) {
                auto search = row;
                search.itemState = selected ? ODS_SELECTED | ODS_FOCUS : 0;
                wtl::DrawSidebarItem(search, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, true, {},
                    wtl::SidebarButtonState::None, wtl::SidebarContent::AcceptedSearch);
                GdiFlush();
                const int expected = base + (255 - base) / 2;
                assert(alpha(60, 16) >= expected && alpha(60, 16) <= expected + 1);
                assert(alpha(60, 1) == alpha(60, 16) && alpha(60, 0) == base);
            }
        };
        checkSearch();

        wtl::Theme::SetMode(wtl::Theme::Mode::Light);
        SendMessageW(button, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        GdiFlush();
        const auto lightPressed = pixels[16 * stride + 30];
        assert(GetPixel(dc, 0, 16) == wtl::Theme::Current().border);
        assert(GetPixel(dc, 1, 16) == GetPixel(dc, 30, 16));
        assert(lightPressed.rgbRed >= lightPressed.rgbBlue && lightPressed.rgbReserved == pressed);
        DestroyWindow(button);

        // Light selections use the white surface with a little backdrop showing through.
        wtl::DrawSidebarItem(
            row, false, nullptr, nullptr, wtl::SidebarMetrics(16), false, false, {}, wtl::SidebarButtonState::None);
        GdiFlush();
        const auto& pill = pixels[16 * stride + 30];
        assert(alpha(0, 16) == base && pill.rgbReserved > 235 && pill.rgbReserved < 255);
        assert(pill.rgbRed > 230 && pill.rgbGreen > 230 && pill.rgbBlue > 230);
        assert(alpha(60, 0) == base && alpha(60, 1) == alpha(60, 16));
        assert(pill.rgbReserved == alpha(60, 16) && alpha(60, 16) == alpha(98, 16));
        checkSelectedHover();
        checkSearch();
        wtl::Theme::SetMode(wtl::Theme::Mode::Dark);
        DestroyWindow(list);

        const auto slider = Child(parent, TRACKBAR_CLASSW, TBS_NOTICKS);
        assert(wtl::Slider::Attach(slider));
        SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELONG(-50, 50));
        NMCUSTOMDRAW draw {};
        draw.hdr.hwndFrom = slider;
        draw.dwDrawStage = CDDS_PREPAINT;
        draw.hdc = dc;
        SendMessageW(slider, TBM_SETPOS, TRUE, 0);
        assert(wtl::Slider::Draw(draw) == CDRF_SKIPDEFAULT);
        GdiFlush();
        assert(GetPixel(dc, 32, 16) == wtl::Theme::Current().accent);
        assert(GetPixel(dc, 60, 16) == wtl::Theme::Current().foreground);
        assert(alpha(90, 16) > base && alpha(90, 16) < 255);

        // The light theme uses a white handle even though its text is dark.
        wtl::Theme::SetMode(wtl::Theme::Mode::Light);
        assert(wtl::Slider::Draw(draw) == CDRF_SKIPDEFAULT);
        assert(GetPixel(dc, 60, 16) == wtl::Theme::Current().surface);
        assert(GetPixel(dc, 32, 16) == wtl::Theme::Current().accent);
        wtl::Theme::SetMode(wtl::Theme::Mode::Dark);

        // Clicking beyond either end of the rounded track must reach the full range.
        for (int x : { 0, 119 }) {
            SendMessageW(slider, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, 16));
            SendMessageW(slider, WM_LBUTTONUP, 0, MAKELPARAM(x, 16));
            assert(SendMessageW(slider, TBM_GETPOS, 0, 0) == (x ? 50 : -50));
        }

        /* the docked equalizer shares the frame tint across the dialog, labels and bands. */
        const auto horizontal = wtl::Slider::TrackBounds(slider);
        DestroyWindow(slider);
        const auto pane = CreateWindowExW(0, L"#32770", L"", WS_CHILD | DS_CONTROL, 0, 0, 32, 120, parent, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(pane);
        wtl::Theme::ApplyCaption(pane);
        const auto label = Child(pane, WC_STATICW, SS_CENTER);
        assert(wtl::Label::Attach(label));
        RemovePropW(parent, wtl::BackdropProperty);
        SendMessageW(pane, WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(label));
        assert(GetBkColor(dc) == wtl::Theme::Current().background);
        assert(SetPropW(parent, wtl::BackdropProperty, parent));
        const auto checkTint = [&](HWND child, UINT message) {
            PatBlt(dc, 0, 0, 32, 32, BLACKNESS);
            SendMessageW(child, message, reinterpret_cast<WPARAM>(dc), 0);
            GdiFlush();
            assert(alpha(0, 0) == base);
        };
        checkTint(pane, WM_ERASEBKGND);
        checkTint(label, WM_PRINTCLIENT);
        const auto enable = Child(pane, WC_BUTTONW, BS_AUTOCHECKBOX);
        wtl::Theme::ApplyCaption(pane);
        checkTint(enable, WM_PRINTCLIENT);
        wtl::Theme::SetMode(wtl::Theme::Mode::Light);
        checkTint(enable, WM_PRINTCLIENT);
        wtl::Theme::SetMode(wtl::Theme::Mode::Dark);
        const auto band = Child(pane, TRACKBAR_CLASSW, TBS_VERT | TBS_NOTICKS);
        assert(wtl::Slider::Attach(band));
        MoveWindow(band, 0, 0, 32, 120, FALSE);
        const auto vertical = wtl::Slider::TrackBounds(band);
        assert(vertical.top == horizontal.left && vertical.bottom == horizontal.right);
        assert(vertical.right - vertical.left == horizontal.bottom - horizontal.top);
        SendMessageW(band, TBM_SETRANGE, FALSE, MAKELONG(0, 400));
        SendMessageW(band, TBM_SETPOS, TRUE, 100);
        draw.hdr.hwndFrom = band;
        assert(wtl::Slider::Draw(draw, true) == CDRF_SKIPDEFAULT);
        GdiFlush();
        assert(alpha(0, 0) == base);
        const auto marker = vertical.top + MulDiv(vertical.bottom - vertical.top - 1, 100, 400);
        assert(GetPixel(dc, 16, marker) == wtl::Theme::Current().foreground);
        assert(GetPixel(dc, 16, 53) == wtl::Theme::Current().accent);
        assert(GetPixel(dc, 16, 82) != wtl::Theme::Current().accent);
        for (int y : { 0, 119 }) {
            SendMessageW(band, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(16, y));
            SendMessageW(band, WM_LBUTTONUP, 0, MAKELPARAM(16, y));
            assert(SendMessageW(band, TBM_GETPOS, 0, 0) == (y ? 400 : 0));
        }
        DestroyWindow(pane);
        EndBufferedPaint(buffer, FALSE);
        RemovePropW(parent, wtl::BackdropProperty);
    }
}

int main() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token {};
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_BAR_CLASSES };
    assert(InitCommonControlsEx(&controls));
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    assert(SUCCEEDED(BufferedPaintInit()));
    Owner owner;
    const auto parent = CreateWindowW(
        L"STATIC", L"", WS_POPUP, -32000, -32000, 120, 32, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    assert(parent && SetWindowSubclass(parent, OwnerInput, 1, reinterpret_cast<DWORD_PTR>(&owner)));
    ShowWindow(parent, SW_SHOWNOACTIVATE);
    auto screen = GetDC(parent);
    auto dc = CreateCompatibleDC(screen);
    auto bitmap = CreateCompatibleBitmap(screen, 120, 32);
    assert(screen && dc && bitmap);
    auto previous = SelectObject(dc, bitmap);
    CheckLabels(parent, dc, owner);
    CheckListBox(parent, dc, owner);
    CheckSidebar(parent, dc, owner);
    CheckHoverFade(parent, dc, false);
    CheckHoverFade(parent, dc, true);
    CheckBranches(parent, dc, owner);
    CheckToolbar(parent, dc, owner);
    CheckTabButton(parent, dc);
    CheckAcrylicControls(parent, dc);
    const wtl::SidebarMetrics metrics(16);
    assert(metrics.iconLeft == 12 && metrics.textLeft == 34);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(parent, screen);
    DestroyWindow(parent);
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(token);
}
