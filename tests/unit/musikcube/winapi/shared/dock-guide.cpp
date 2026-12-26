#include "layout/docking.h"
#include "layout/floating-pane.h"
#include "layout/display-scale.h"
#include "theme/theme.h"
#include <objidl.h>
#include <gdiplus.h>
#undef NDEBUG
#include <cassert>

namespace {
    enum class Pane { Main, Side, Bottom };
    using Tree = wtl::DockTree<Pane, Pane::Main, 3>;

    void CheckTreeCopy() {
        Tree original;
        original.Arrange({ 0, 0, 800, 600 });
        assert(original.Move(Pane::Side, Pane::Main, wtl::DockEdge::Left, { 150, 0 }));
        // A snapshot taken before arrangement keeps the pending pane size.
        Tree proposal = original;
        proposal.Arrange({ 0, 0, 800, 600 });
        assert(proposal.Bounds(Pane::Side).right == 150);
        assert(original.Bounds(Pane::Side).right == 0);
        assert(proposal.Move(Pane::Bottom, Pane::Side, wtl::DockEdge::Bottom));
        proposal.Arrange({ 0, 0, 800, 600 });
        assert(!original.Contains(Pane::Bottom));
        RECT before = proposal.Bounds(Pane::Bottom);
        original = std::move(proposal);
        original.Arrange({ 0, 0, 800, 600 });
        RECT after = original.Bounds(Pane::Bottom);
        assert(EqualRect(&before, &after));
    }

    void CheckGestures(HWND frame) {
        using wtl::DockBar;
        using wtl::Docking;
        Docking docking;
        const DockBar tabs { { 0, 0, 800, 600 }, 34 };
        const DockBar controls { tabs.Remaining(false), 60 };
        assert(controls.Bounds(false).bottom == tabs.Bounds(false).top);
        assert(controls.Remaining(false).bottom == 506);
        assert(controls.Remaining(true).top == 60);
        assert(tabs.Remaining(true).top == 34);

        std::optional<bool> top;
        auto begin = [&] {
            docking.Begin(frame, { 300, 10 }, Docking::Bar(L"Tabs", tabs, [&](bool value) {
                assert(GetCapture() != frame);
                top = value;
            }));
            assert(GetCapture() == frame);
        };
        constexpr auto bottom = MAKELPARAM(300, 590);
        begin();
        SendMessageW(frame, WM_LBUTTONUP, 0, MAKELPARAM(300, 10));
        assert(!top);
        begin();
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, bottom);
        SendMessageW(frame, WM_CANCELMODE, 0, 0);
        assert(!top && GetCapture() != frame);
        begin();
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, bottom);
        ReleaseCapture();
        assert(!top && !docking.Cancel());
        begin();
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, bottom);
        SendMessageW(frame, WM_LBUTTONUP, 0, MAKELPARAM(300, 605));
        assert(!top);
        begin();
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, bottom);
        assert(!top);
        SendMessageW(frame, WM_LBUTTONUP, 0, bottom);
        assert(top == false);

        const auto scale = wtl::DisplayScale::For(frame);
        const RECT area { 0, 0, scale.Logical(800), scale.Logical(600) };
        Tree tree;
        auto arrange = [&](Tree& next) {
            next.Arrange(area);
        };
        assert(tree.Move(Pane::Side, Pane::Main, wtl::DockEdge::Left, { 100, 0 }));
        arrange(tree);
        bool floated = false;
        auto pane = Docking::Pane(L"Side", tree, Pane::Side, { 100, 0 }, arrange, [&](Tree next) {
            tree = std::move(next);
        });
        docking.Begin(frame, { 30, 40 }, pane, [&](POINT point) {
            floated = point.x < 0;
        });
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(-10, 40));
        assert(!floated);
        SendMessageW(frame, WM_LBUTTONUP, 0, MAKELPARAM(-10, 40));
        assert(floated);

        docking.Begin(frame, { 30, 40 }, pane);
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(795, 250));
        assert(tree.Bounds(Pane::Side).left == 0);
        SendMessageW(frame, WM_LBUTTONUP, 0, MAKELPARAM(795, 250));
        const auto side = tree.Bounds(Pane::Side);
        assert(side.right == area.right && side.left > 0);

        const POINT divider { scale.Pixels(side.left - 2), 200 };
        int saved = 0;
        docking.BeginResize(
            frame, divider, tree,
            [&] {
                arrange(tree);
            },
            [&] {
                ++saved;
            });
        assert(GetCapture() == frame);
        // Moving past the maximum and reversing direction must still resize
        // the same splitter, even after the pointer has left the frame.
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(980, divider.y));
        const auto moved = MAKELPARAM(divider.x - 40, divider.y);
        SendMessageW(frame, WM_MOUSEMOVE, MK_LBUTTON, moved);
        assert(tree.Bounds(Pane::Side).left < side.left && saved == 0);
        SendMessageW(frame, WM_LBUTTONUP, 0, moved);
        assert(saved == 1 && GetCapture() != frame);

        docking.TrackFloating(frame, { 5, 250 }, pane);
        assert(tree.Bounds(Pane::Side).left > 0);
        docking.FinishFloating();
        assert(tree.Bounds(Pane::Side).left == 0);
    }

    void CheckFloatingPane(HWND frame) {
        HWND child = CreateWindowW(L"STATIC", L"Content", WS_CHILD | WS_VISIBLE, 10, 10, 240, 150, frame, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(child);
        wtl::FloatingPane floating;
        for (bool addHeading : { true, false }) {
            assert(floating.Create(frame, { 25, 30 }, L"Pane", { child }, addHeading));
            assert(GetParent(child) == floating.window && GetWindow(floating.window, GW_OWNER) == frame);
            assert(bool(floating.heading) == addHeading);
            floating.RefreshLayout();
            const auto size = floating.ContentSize();
            assert(size.cx > 0 && size.cy > 0);
            const auto window = floating.window;
            floating.Detach();
            assert(!IsWindow(window) && GetParent(child) == frame);
        }
        DestroyWindow(child);
    }

    void CheckGuide(HWND frame) {
        using wtl::DockEdge;
        wtl::DockGuide guide;
        const auto scale = wtl::DisplayScale::For(frame);
        const RECT pane { 100, 100, 700, 500 };
        std::optional<DockEdge> hit;
        bool root = false;
        const auto preview = [&](DockEdge edge, bool outer) {
            hit = edge;
            root = outer;
            return RECT { 100, 100, 400, 500 };
        };

        // Test explicit targets before the pane's implicit edge.
        guide.Show(frame, { 400 - scale.Pixels(29), 300 }, L"Panel", pane, DockEdge::Top, preview);
        assert(hit == DockEdge::Left && !root);
        guide.Show(frame, { 400, scale.Pixels(21) }, L"Panel", pane, std::nullopt, preview);
        assert(hit == DockEdge::Top && root);
        guide.Show(frame, { 699, 300 }, L"Panel", pane, DockEdge::Right, preview);
        assert(hit == DockEdge::Right && !root);

        // Neither the guide nor the badge can consume the mouse or focus.
        struct Windows {
            HWND frame;
            std::vector<HWND> guides;
        } windows { frame };
        EnumThreadWindows(
            GetCurrentThreadId(),
            [](HWND hwnd, LPARAM data) -> BOOL {
                auto& list = *reinterpret_cast<Windows*>(data);
                if (GetWindow(hwnd, GW_OWNER) == list.frame && IsWindowVisible(hwnd)) {
                    list.guides.push_back(hwnd);
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&windows));
        assert(windows.guides.size() == 2);
        for (const auto popup : windows.guides) {
            const auto style = GetWindowLongPtrW(popup, GWL_EXSTYLE);
            constexpr auto overlay = WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE;
            assert((style & overlay) == overlay);
        }
        hit.reset();
        guide.Show(frame, { 400, 300 }, L"Panel", pane, std::nullopt, preview);
        assert(!hit);

        const RECT available { 0, 34, 800, 600 };
        assert(guide.ShowBar(frame, { 50, 20 }, L"Bar", available, 60) == true);
        assert(guide.ShowBar(frame, { 50, 580 }, L"Bar", available, 60) == false);
        assert(!guide.ShowBar(frame, { 50, 300 }, L"Bar", available, 60));
        assert(!guide.ShowBar(frame, { -10, 20 }, L"Bar", available, 60));
        for (const auto popup : windows.guides) {
            assert(!IsWindow(popup));
        }
        guide.Hide();
    }
}

int main() {
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR token {};
    assert(Gdiplus::GdiplusStartup(&token, &init, nullptr) == Gdiplus::Ok);
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    HWND frame = CreateWindowW(
        L"STATIC", L"", WS_POPUP, -32000, -32000, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    assert(frame);
    ShowWindow(frame, SW_SHOWNOACTIVATE);
    CheckTreeCopy();
    CheckGuide(frame);
    CheckGestures(frame);
    CheckFloatingPane(frame);
    DestroyWindow(frame);
    Gdiplus::GdiplusShutdown(token);
}
