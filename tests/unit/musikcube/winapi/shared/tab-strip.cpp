#include "controls/tab-strip.h"
#include "layout/child-layout.h"
#include "drawing/panel.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#undef NDEBUG
#include <cassert>

namespace {
    void CheckTabEdges(HWND tabs, int outlineY, int seamY) {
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
    strip.SetItems({ { L"Pinned" }, { L"Active", L"", true }, { L"Offline", L"", true, true } }, 1);
    RECT first {};
    assert(TabCtrl_GetItemRect(tabs, 0, &first));
    const int edge = first.bottom - 1;
    strip.SetMetrics(100, edge);
    CheckTabEdges(tabs, first.top, edge - 1);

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

    DestroyWindow(host);
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(token);
}
