#include "animation/activity-sweep.h"
#include "controls/tab-strip.h"
#include "layout/child-layout.h"
#include "layout/display-scale.h"
#include "drawing/panel.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#undef NDEBUG
#include <cassert>

namespace {
    void CheckSweep() {
        wtl::ActivityPhases phases;
        const auto first = phases.For(0);
        const auto next = phases.For(3);
        const auto third = phases.For(1);
        const auto distance = [](double a, double b) {
            const double gap = std::abs(a - b);
            return std::min(gap, 1 - gap);
        };
        assert(distance(first, next) > 0.39);
        assert(distance(first, third) > 0.19 && distance(next, third) > 0.19);
        phases.Retain([](int key) {
            return key != 3;
        });
        assert(phases.For(1) == third && phases.For(0) == first);

        /* relayout and a delayed refresh must not skip a stretch of the rail. */
        phases.Advance(830.0, 50);
        const auto before = phases.Advance(830.016, 50);
        assert(phases.Advance(830.016, 188) == before);
        const auto after = phases.Advance(830.216, 188);
        assert(after > before && after - before < 0.02);

        /* short and long tabs should each wrap once in two seconds. */
        for (int width : { 50, 122, 188 }) {
            wtl::ActivityPhases clock;
            auto previous = wtl::ActivitySweep::At(clock.Advance(0, width));
            int wraps = 0;
            for (int frame = 1; frame <= 120; ++frame) {
                const auto sweep = wtl::ActivitySweep::At(clock.Advance(frame / 60.0, width));
                if (sweep.tail < previous.tail) {
                    assert(previous.head < previous.tail);
                    ++wraps;
                }
                const float length = sweep.head - sweep.tail + (sweep.head < sweep.tail ? 1 : 0);
                assert(length > 0.18f && length < 0.35f);
                previous = sweep;
            }
            assert(wraps == 1);
        }
    }

    void CheckResizePreview(HWND host, HWND tabs) {
        BOOL animate = FALSE;
        if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0) || !animate) {
            return;
        }

        SetWindowPos(host, nullptr, -3000, -3000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(tabs, SW_SHOWNOACTIVATE);
        ShowWindow(host, SW_SHOWNOACTIVATE);
        RedrawWindow(tabs, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

        /* live resize draws via WM_PRINTCLIENT. two running sweeps must
        keep their stagger instead of both reverting to the centered bar. */
        RECT bounds {}, first {}, second {};
        GetClientRect(tabs, &bounds);
        assert(TabCtrl_GetItemRect(tabs, 0, &first));
        assert(TabCtrl_GetItemRect(tabs, 1, &second));
        HDC target = GetDC(tabs), dc = nullptr;
        BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP | BPPF_ERASE };
        auto buffer = BeginBufferedPaint(target, &bounds, BPBF_TOPDOWNDIB, &params, &dc);
        assert(buffer && dc);
        SendMessageW(tabs, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        const auto scale = wtl::DisplayScale::For(tabs, 100);
        const int y = first.bottom - std::max(3, scale.Pixels(3)) - 1;
        int different = 0;
        const auto accent = wtl::Theme::Current().accent;
        for (int x = 0; x < first.right - first.left; ++x) {
            different += (GetPixel(dc, first.left + x, y) == accent) != (GetPixel(dc, second.left + x, y) == accent);
        }
        assert(different > 5);
        EndBufferedPaint(buffer, FALSE);
        ReleaseDC(tabs, target);
        ShowWindow(host, SW_HIDE);
    }

    void CheckTabEdges(HWND tabs, int outlineY, int seamY, int zoom = 100) {
        // Render into a 32-bit buffer even on desktops without acrylic.
        RECT bounds {};
        GetClientRect(tabs, &bounds);
        HDC target = GetDC(tabs), dc = nullptr;
        BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP | BPPF_ERASE };
        auto buffer = BeginBufferedPaint(target, &bounds, BPBF_TOPDOWNDIB, &params, &dc);
        assert(buffer && dc);

        // The straight edge should continue the stroke between the rounded corners.
        RECT selected {};
        assert(TabCtrl_GetItemRect(tabs, TabCtrl_GetCurSel(tabs), &selected));
        SendMessageW(tabs, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(GetPixel(dc, (selected.left + selected.right) / 2, outlineY) == wtl::Theme::Current().tabOutline);

        /* the busy tab keeps its icon and label area. the marker faces the
        label's lower edge even when the strip is below the content. */
        RECT first {};
        assert(TabCtrl_GetItemRect(tabs, 0, &first));
        const int bottom = outlineY < seamY ? seamY + 2 : outlineY + 1;
        const int center = (first.left + first.right) / 2;
        /* every row through the straight part of the stroke must be fully opaque. */
        const auto scale = wtl::DisplayScale::For(tabs, zoom);
        const int top = bottom - std::max(3, scale.Pixels(3)) - scale.Pixels(2);
        for (int y = top; y < top + scale.Pixels(2); ++y) {
            assert(GetPixel(dc, center, y) == wtl::Theme::Current().accent);
        }
        if (outlineY < seamY) {
            /* leave a row of tab background between the underline and the seam. */
            const auto background = GetPixel(dc, first.left + scale.Pixels(6), seamY - 1);
            assert(GetPixel(dc, center, seamY - 1) == background);
        }

        // A translucent pixel at either foot of the selected tab produces
        // a bright speck when Windows composites it over the backdrop.
        const HWND host = GetParent(tabs);
        assert(SetPropW(host, wtl::BackdropProperty, host));
        SendMessageW(tabs, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        RemovePropW(host, wtl::BackdropProperty);
        GdiFlush();
        RGBQUAD* pixels = nullptr;
        int stride = 0;
        assert(SUCCEEDED(GetBufferedPaintBits(buffer, &pixels, &stride)));
        assert(seamY >= 0 && seamY < bounds.bottom);
        for (int x = 0; x < bounds.right; ++x) {
            assert(pixels[seamY * stride + x].rgbReserved == 255);
        }
        EndBufferedPaint(buffer, FALSE);
        ReleaseDC(tabs, target);
    }
}

int main() {
    CheckSweep();
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token {};
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    assert(SUCCEEDED(BufferedPaintInit()));
    wtl::Theme::Initialize(wtl::Theme::Mode::Light);
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_TAB_CLASSES };
    assert(InitCommonControlsEx(&controls));

    const auto instance = GetModuleHandleW(nullptr);
    HWND host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 600, 60, nullptr, nullptr, instance, nullptr);
    HWND tabs = CreateWindowW(WC_TABCONTROLW, nullptr, WS_CHILD | TCS_FIXEDWIDTH | TCS_TOOLTIPS, 0, 0, 600, 60, host,
        nullptr, instance, nullptr);
    assert(host && tabs);

    // Use the native rectangles so the test follows the current Windows metrics.
    wtl::TabStrip strip;
    std::vector<int> closed;
    int selected = -1;
    int menu = -1;
    strip.Attach(
        tabs,
        [&](int index) {
            closed.push_back(index);
        },
        [&](int index) {
            selected = index;
        },
        {},
        [&](int index) {
            menu = index;
        });
    TabCtrl_SetItemSize(tabs, 120, 28);
    strip.SetItems({ { L"Pinned" }, { L"Active", L"", true, false, L"", 1 }, { L"Offline", L"", true, true } }, 1);
    RECT first {};
    assert(TabCtrl_GetItemRect(tabs, 0, &first));
    const int edge = first.bottom - 1;
    strip.SetActivity(0, L"Indexing");
    for (int zoom : { 80, 100, 150, 200 }) {
        strip.SetMetrics(zoom, edge);
        CheckTabEdges(tabs, first.top, edge - 1, zoom);
    }
    strip.SetMetrics(100, edge);
    strip.SetActivity(1, L"Indexing");
    CheckResizePreview(host, tabs);
    strip.SetActivity(1, {});

    auto send = [&](UINT message, int index) {
        RECT bounds {};
        assert(TabCtrl_GetItemRect(tabs, index, &bounds));
        const auto point = MAKELPARAM((bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2);
        SendMessageW(tabs, message, message == WM_MBUTTONDOWN ? MK_MBUTTON : 0, point);
    };

    // Opening the menu on an offline tab must not select it or start a retry.
    send(WM_RBUTTONDOWN, 2);
    send(WM_RBUTTONUP, 2);
    assert(menu == 2 && selected == -1 && TabCtrl_GetCurSel(tabs) == 1 && closed.empty());

    // A close request needs a matching press and release on a closable tab.
    send(WM_MBUTTONDOWN, 0);
    send(WM_MBUTTONUP, 0);
    send(WM_MBUTTONDOWN, 2);
    send(WM_MBUTTONUP, 1);
    send(WM_MBUTTONDOWN, 2);
    SendMessageW(tabs, WM_CANCELMODE, 0, 0);
    send(WM_MBUTTONUP, 2);
    assert(closed.empty());

    // The owner decides whether to accept the request. A background tab
    // must stay in the background while its confirmation is open.
    send(WM_MBUTTONDOWN, 2);
    assert(closed.empty());
    send(WM_MBUTTONUP, 2);
    assert(closed.size() == 1 && closed.back() == 2);
    assert(selected == -1 && TabCtrl_GetCurSel(tabs) == 1);

    send(WM_MBUTTONDOWN, 1);
    send(WM_MBUTTONUP, 1);
    assert(closed.size() == 2 && closed.back() == 1);
    assert(GetCapture() != tabs);
    // Move the whole strip into an offset bottom bar. The mirrored tabs
    // and the adjacent button must both follow the new content edge.
    HWND add = CreateWindowW(L"BUTTON", L"+", WS_CHILD, 0, 0, 0, 0, host, nullptr, instance, nullptr);
    assert(add);
    wtl::ChildLayout layout(host);
    strip.Arrange(layout, add, { 8, 100, 592, 160 }, true);
    layout.Apply();
    strip.SetActivity(0, L"Indexing");
    CheckTabEdges(tabs, 60 - 1 - first.top, 60 - edge);
    auto bounds = [&](HWND child) {
        RECT r {};
        GetWindowRect(child, &r);
        MapWindowPoints(nullptr, host, reinterpret_cast<POINT*>(&r), 2);
        return r;
    };
    assert(bounds(tabs).left == 8 && bounds(tabs).top == 100 && bounds(tabs).bottom == 160);
    assert(bounds(add).left >= bounds(tabs).right && bounds(add).top >= 130 && bounds(add).bottom <= 160);
    RECT last {};
    assert(TabCtrl_GetItemRect(tabs, 2, &last));
    const auto point = MAKELPARAM((last.left + last.right) / 2, 48);
    menu = -1;
    SendMessageW(tabs, WM_RBUTTONUP, 0, point);
    assert(menu == 2);
    SendMessageW(tabs, WM_MBUTTONDOWN, MK_MBUTTON, point);
    SendMessageW(tabs, WM_MBUTTONUP, 0, point);
    assert(closed.size() == 3 && closed.back() == 2 && selected == -1);

    /* a rename can change the width without changing the tab count. */
    auto rename = [&](const std::wstring& title) {
        strip.SetItems({ { L"Local" }, { title, L"network-server", true } }, 0);
        strip.FitItems();
        RECT tab {};
        assert(TabCtrl_GetItemRect(tabs, 1, &tab));
        return tab.right - tab.left;
    };
    const auto narrow = rename(L"A");
    assert(rename(L"Listening room library") > narrow);
    const auto capped = rename(std::wstring(200, L'W'));
    const std::wstring name(300, L'W');
    assert(rename(name) == capped);
    NMTTDISPINFOW tip {};
    tip.hdr = { TabCtrl_GetToolTips(tabs), 1, TTN_GETDISPINFOW };
    assert(tip.hdr.hwndFrom);
    SendMessageW(tabs, WM_NOTIFY, 1, reinterpret_cast<LPARAM>(&tip));
    assert(tip.lpszText && tip.lpszText == name);
    strip.SetActivity(1, L"Indexing 123");
    SendMessageW(tabs, WM_NOTIFY, 1, reinterpret_cast<LPARAM>(&tip));
    assert(tip.lpszText == name + L" \u2014 Indexing 123");
    strip.SetActivity(1, {});
    SendMessageW(tabs, WM_NOTIFY, 1, reinterpret_cast<LPARAM>(&tip));
    assert(tip.lpszText == name);

    DestroyWindow(host);
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(token);
}
