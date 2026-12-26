#include "controls/splitter.h"
#include "layout/display-scale.h"
#include "layout/child-layout.h"
#include "layout/dock-splitters.h"
#include "drawing/frame.h"
#include "theme/theme.h"
#include <commctrl.h>
#undef NDEBUG
#include <cassert>

namespace {
    enum class Pane { Main, Side, Other };
    using Tree = wtl::DockTree<Pane, Pane::Main, 3>;

    void CheckStyle(HWND divider, wtl::Splitter::Style style) {
        RECT bounds {};
        GetClientRect(divider, &bounds);
        HDC target = GetDC(divider), dc = nullptr;
        BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP | BPPF_ERASE };
        auto buffer = BeginBufferedPaint(target, &bounds, BPBF_TOPDOWNDIB, &params, &dc);
        assert(buffer && dc);

        /* the center of a plain divider should match the surrounding frame. */
        SendMessageW(divider, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        const auto& colors = wtl::Theme::Current();
        const auto expected = style == wtl::Splitter::Style::Plain ? colors.background : colors.mutedForeground;
        assert(GetPixel(dc, bounds.right / 2, bounds.bottom / 2) == expected);
        EndBufferedPaint(buffer, FALSE);
        ReleaseDC(divider, target);
    }

    void CheckClampedDrag(HWND host) {
        Tree tree;
        wtl::Docking docking;
        const auto scale = wtl::DisplayScale::For(host);
        auto arrange = [&] {
            tree.Arrange({ 0, 0, 800, 600 }, {}, { 156, 50 });
        };

        /* the sidebar's saved 17% is narrower than its minimum here.
        a drag with no net horizontal movement must preserve that share. */
        assert(tree.Deserialize(L"H1700(1,0)"));
        arrange();
        const auto saved = tree.Serialize();
        const int width = tree.Bounds(Pane::Side).right;
        assert(width == 156);
        const POINT start { scale.Pixels(width + 1), scale.Pixels(100) };
        const auto along = MAKELPARAM(start.x, start.y + scale.Pixels(20));
        docking.BeginResize(host, start, tree, arrange);
        SendMessageW(host, WM_MOUSEMOVE, MK_LBUTTON, along);
        assert(tree.Serialize() == saved);

        /* returning to the start must also undo an earlier preview. */
        SendMessageW(host, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(start.x + scale.Pixels(40), start.y));
        assert(tree.Bounds(Pane::Side).right > width);
        SendMessageW(host, WM_LBUTTONUP, 0, along);
        assert(tree.Serialize() == saved && tree.Bounds(Pane::Side).right == width);
    }

    void CheckDockSplitters(HWND host) {
        Tree tree;
        wtl::Docking docking;
        wtl::DockSplitters<Tree> splitters(tree, docking);
        splitters.SetStyle(wtl::Splitter::Style::Plain);
        int commits = 0;
        int zoom = 100;
        auto arrange = [&] {
            tree.Arrange({ 0, 0, 600, 400 });
            wtl::ChildLayout batch(host);
            splitters.Arrange(batch, zoom);
            batch.Apply();
        };
        assert(splitters.Create(host, L"Dock divider", arrange, [&] {
            ++commits;
        }));
        const auto first = FindWindowExW(host, nullptr, L"STATIC", L"Dock divider");
        const auto second = FindWindowExW(host, first, L"STATIC", L"Dock divider");
        assert(first && second);
        const auto visible = [](HWND window) {
            return !!(GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE);
        };

        /* moving the same pane to the bottom reuses its grip. only
        the arrow keys for the new split direction should work. */
        assert(tree.Move(Pane::Side, Pane::Main, wtl::DockEdge::Left));
        arrange();
        const auto grip = visible(first) ? first : second;
        assert(visible(first) != visible(second));
        CheckStyle(grip, wtl::Splitter::Style::Plain);
        const int x = tree.Bounds(Pane::Side).right;
        SendMessageW(grip, WM_KEYDOWN, VK_RIGHT, 0);
        assert(tree.Bounds(Pane::Side).right > x && commits == 1);

        assert(tree.Move(Pane::Side, Pane::Main, wtl::DockEdge::Bottom));
        zoom = 150;
        arrange();
        const int y = tree.Bounds(Pane::Side).top;
        SendMessageW(grip, WM_KEYDOWN, VK_RIGHT, 0);
        assert(tree.Bounds(Pane::Side).top == y && commits == 1);
        SendMessageW(grip, WM_KEYDOWN, VK_DOWN, 0);
        assert(tree.Bounds(Pane::Side).top > y && commits == 2);

        /* the grip starts the drag but the frame owns capture. */
        SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 2));
        assert(GetCapture() == host);
        const auto target = MAKELPARAM(30, wtl::DisplayScale::For(host, zoom).Pixels(y - 40));
        SendMessageW(host, WM_MOUSEMOVE, MK_LBUTTON, target);
        assert(commits == 2);
        SendMessageW(host, WM_LBUTTONUP, 0, target);
        assert(std::abs(tree.Bounds(Pane::Side).top - (y - 40)) <= 3 && GetCapture() != host && commits == 3);

        /* escape must not let a later unrelated save persist the preview. */
        const auto saved = tree.Serialize();
        SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 2));
        SendMessageW(host, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(30, 90));
        const auto preview = tree.Serialize();
        assert(preview != saved);

        /* arrow keys can still reach a focused grip during mouse capture.
        they must not save a layout that escape is about to discard. */
        SendMessageW(grip, WM_KEYDOWN, VK_DOWN, 0);
        assert(tree.Serialize() == preview && commits == 3);
        SendMessageW(host, WM_KEYDOWN, VK_ESCAPE, 0);
        assert(tree.Serialize() == saved && commits == 3 && GetCapture() != host);

        assert(tree.Move(Pane::Other, Pane::Main, wtl::DockEdge::Right));
        arrange();
        assert(visible(first) && visible(second));
        wtl::ChildLayout hidden(host);
        splitters.Hide(hidden);
        hidden.Apply();
        assert(!visible(first) && !visible(second));
        arrange();
        assert(visible(first) && visible(second));
        assert(tree.Remove(Pane::Other) && tree.Remove(Pane::Side));
        arrange();
        assert(!visible(first) && !visible(second));
    }
}

int main() {
    using Splitter = wtl::Splitter;
    using Direction = Splitter::Direction;

    HWND host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 640, 480, nullptr, nullptr, nullptr, nullptr);
    wtl::Frame frame;
    assert(host && frame.Attach(host));
    const auto scale = wtl::DisplayScale::For(host);
    CheckClampedDrag(host);
    CheckDockSplitters(host);

    auto columns = Splitter::Fixed(Direction::Columns, 160);
    const int available = scale.Pixels(600);
    const int initial = scale.Pixels(160);
    int width = 0;
    auto layout = [&] {
        width = columns.Position(available, scale.Pixels(60), scale.Pixels(100));
        wtl::ChildLayout batch(host);
        batch.Place(columns.Window(), width, 0, 14, 300);
        batch.Apply();
    };
    assert(columns.Create(host, L"Sidebar width", layout));
    assert(!columns.Create(host, L"Duplicate", layout));
    const HWND grip = columns.Window();

    /* a narrow host must not permanently overwrite the preferred width. */
    assert(columns.Position(140, 50, 80) == 60);
    assert(columns.Position(0, 50, 80) == 0);
    layout();
    assert(width == initial);
    CheckStyle(grip, Splitter::Style::Grip);
    columns.SetStyle(Splitter::Style::Plain);
    CheckStyle(grip, Splitter::Style::Plain);
    columns.SetStyle(Splitter::Style::Grip);

    /* the grip moves under the pointer. releasing at the original local
    offset must not apply the drag twice. */
    SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 30));
    assert(GetCapture() == grip && wtl::ChildLayout(host).Resizing());
    SendMessageW(grip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(5 + scale.Pixels(40), 30));
    assert(width == scale.Pixels(200));
    SendMessageW(grip, WM_LBUTTONUP, 0, MAKELPARAM(5, 30));
    assert(width == scale.Pixels(200) && GetCapture() != grip);
    assert(!wtl::ChildLayout(host).Resizing());

    /* dragging past the limit and pressing escape restores the last commit. */
    SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 0));
    SendMessageW(grip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(5000, 0));
    assert(width == available - scale.Pixels(100));
    SendMessageW(grip, WM_KEYDOWN, VK_ESCAPE, 0);
    assert(width == scale.Pixels(200) && !columns.CancelDrag());

    auto rows = Splitter::Proportional(Direction::Rows, 0.25);
    int height = 0;
    assert(rows.Create(host, L"Upper height", [&] {
        height = rows.Position(500, 60, 40);
    }));
    assert(rows.Position(300, 60, 40) == 110);
    assert(rows.Position(500, 60, 40) == 160);
    SendMessageW(rows.Window(), WM_KEYDOWN, VK_DOWN, 0);
    assert(height == 160 + scale.Pixels(8));

    /* another control can take capture without a button-up message. */
    SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    SetCapture(rows.Window());
    assert(!wtl::ChildLayout(host).Resizing() && !columns.CancelDrag());
    ReleaseCapture();

    DestroyWindow(host);
    assert(!columns.Window() && !rows.Window());
}
