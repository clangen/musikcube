#include "layout/linear-layout.h"
#undef NDEBUG
#include <cassert>
#include <cstdlib>

namespace {
    using Box = wtl::LinearLayout;
    using Align = Box::Alignment;
    using wtl::Visibility;

    RECT Bounds(HWND child) {
        RECT bounds {};
        GetWindowRect(child, &bounds);
        MapWindowPoints(nullptr, GetParent(child), reinterpret_cast<POINT*>(&bounds), 2);
        return bounds;
    }

    void Check(HWND child, RECT expected) {
        const RECT actual = Bounds(child);
        assert(EqualRect(&expected, &actual));
    }

    void CheckWeights(HWND host, HWND first, HWND second, HWND third) {
        /* two gaps and the minimum widths leave 101 pixels to split 1:2. */
        auto row = Box::Row(3,
            {
                Box::Control(first).Width(20).Height(10).Align(Align::Center),
                Box::Control(second).Width(10, 80).Flex(),
                Box::Control(third).Height(14).Align(Align::End).Flex(2),
            });

        wtl::ChildLayout layout(host);
        row.Arrange(layout, { 10, 20, 147, 50 });
        Check(first, { 0, 0, 1, 1 });
        layout.Apply();
        Check(first, { 10, 30, 30, 40 });
        Check(second, { 33, 20, 77, 50 });
        Check(third, { 80, 36, 147, 50 });

        /* once the second child hits its maximum, the third gets the rest. */
        wtl::ChildLayout wider(host);
        row.Arrange(wider, { 10, 20, 346, 50 });
        wider.Apply();
        Check(second, { 33, 20, 113, 50 });
        Check(third, { 116, 36, 346, 50 });
    }

    void CheckShortage(HWND host, HWND first, HWND second) {
        auto column = Box::Column(2,
            {
                Box::Control(first).Height(40).Width(20),
                Box::Control(second).Height(20, 80).Width(6).Align(Align::Start).Flex(),
            });
        wtl::ChildLayout layout(host);
        column.Arrange(layout, { 2, 10, 12, 42 });
        layout.Apply();
        Check(first, { 2, 10, 12, 30 });
        Check(second, { 2, 32, 8, 42 });

        /* a long caption may shrink before a fixed button gives up space. */
        RECT button {};
        auto row = Box::Row(2, { Box::Text(first).Width(8, 200), Box::Region(button).Width(32) });
        SetWindowTextW(first, L"A much longer caption");
        wtl::ChildLayout narrow(host);
        row.Arrange(narrow, { 0, 0, 50, 30 });
        narrow.Apply();
        Check(first, { 0, 0, 16, 30 });
        assert(button.left == 18 && button.right == 50);
    }

    void CheckMeasurement(HWND host, HWND label, HWND other) {
        SetWindowTextW(label, L"Hi");
        auto caption = Box::Text(label);
        const auto size = caption.Measure(500);
        assert(size.cx > 0 && size.cy > 0);

        /* a content-sized row contributes its tallest child and padding
        to the outer column. measuring alone must leave all outputs alone. */
        RECT marker {};
        auto row = Box::Row(4,
            {
                Box::Text(label).Padding(5, 3),
                Box::Region(marker).Width(10),
            });
        auto page = Box::Column(2, { row, Box::Control(other).Height(8) });
        page.Padding(7, 6);
        const auto before = Bounds(label);
        const auto desired = page.Measure(500);
        assert(desired.cx == size.cx + 10 + 4 + 10 + 14);
        assert(desired.cy == size.cy + 6 + 2 + 8 + 12);
        Check(label, before);
        assert(IsRectEmpty(&marker));

        wtl::ChildLayout layout(host);
        page.Arrange(layout, { 0, 0, 500, desired.cy });
        assert(marker.left == 7 + size.cx + 10 + 4);
        assert(marker.top == 6 && marker.bottom == 6 + size.cy + 6);
        layout.Apply();

        /* changing only the caption must invalidate the preferred size. */
        SetWindowTextW(label, L"A much longer caption");
        const int previous = marker.left;
        wtl::ChildLayout updated(host);
        page.Arrange(updated, { 0, 0, 500, desired.cy });
        assert(marker.left > previous);
        updated.Apply();
        assert(Bounds(label).right + 4 == marker.left);
    }

    void CheckWrapping(HWND host, HWND label, HWND other) {
        SetWindowTextW(label, L"Drag the divider to change the width of this panel.");
        auto stack = Box::Column(5,
            {
                Box::Text(label, Box::TextFlow::Wrap),
                Box::Control(other).Flex(),
            });
        RECT grip {};
        auto row = Box::Row(0, { Box::Region(grip).Width(14), stack.Flex() });

        /* the label must wrap at the width left after the splitter. its
        new height must reach the outer row on the very same resize. */
        const SIZE narrow = row.Measure(126);
        const SIZE wide = row.Measure(480);
        assert(narrow.cy > wide.cy);

        /* a caller can size a window to the result of `Measure()`. the
        returned height must fit the caption at the returned width, even
        when a flexible sibling takes half the row. */
        RECT spacer {};
        auto balanced = Box::Row(0,
            {
                Box::Text(label, Box::TextFlow::Wrap).Flex(),
                Box::Region(spacer).Flex(),
            });
        const SIZE preferred = balanced.Measure(2000);
        assert(preferred.cy == balanced.Measure(preferred.cx).cy);

        for (int width : { 126, 480, 126 }) {
            wtl::ChildLayout layout(host);
            row.Arrange(layout, { 0, 0, width, 240 });
            layout.Apply();
            const int split = width == 126 ? narrow.cy : wide.cy;
            Check(label, { 14, 0, width, split - 5 });
            Check(other, { 14, split, width, 240 });
        }
    }

    void CheckNesting(HWND host, HWND first, HWND second, HWND third) {
        RECT footer {};
        auto side = Box::Column(4, { Box::Control(second).Flex(), Box::Control(third).Flex() });
        auto body = Box::Row(5, { Box::Control(first).Flex(2), side.Flex() });
        auto page = Box::Column(3,
            {
                body.Flex(),
                Box::Region(footer).Height(16).Width(42).Align(Align::End),
            });

        for (int width : { 125, 301, 4, 0, 348, 301, 125 }) {
            wtl::ChildLayout layout(host);
            const RECT before = Bounds(first);
            page.Arrange(layout, { 5, 7, 5 + width, 106 });
            assert(footer.top == 90 && footer.bottom == 106);
            assert(footer.right == 5 + width && footer.left == (width < 42 ? 5 : footer.right - 42));
            Check(first, before);
            layout.Apply();

            const RECT left = Bounds(first);
            const RECT right = Bounds(second);
            assert(left.left == 5 && left.right <= right.left && right.right == 5 + width);
            assert(left.top == 7 && left.bottom == 87);
            if (width >= 7) {
                assert(right.left - left.right == 5);
                assert(std::abs((left.right - left.left) - 2 * (right.right - right.left)) <= 1);
            }
            Check(second, { right.left, 7, right.right, 45 });
            Check(third, { right.left, 49, right.right, 87 });
        }
    }

    bool Shown(HWND child) {
        return (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
    }

    void CheckVisibility(HWND host, HWND first, HWND second, HWND third) {
        /* test with a hidden parent. a child's requested visibility
        must survive until its host is shown. */
        const RECT bounds { 0, 0, 100, 30 };
        auto row = Box::Row(4,
            {
                Box::Control(first, Visibility::Visible).Width(20),
                Box::Text(second).Width(36).SetVisibility(Visibility::Invisible),
                Box::Control(third).Flex(),
            });
        assert(row.Measure(100).cx == 64);
        wtl::ChildLayout layout(host);
        row.Arrange(layout, bounds);
        layout.Apply();
        assert(Shown(first) && !Shown(second) && !Shown(third));
        Check(second, { 24, 0, 60, 30 });
        Check(third, { 64, 0, 100, 30 });

        /* removing a padded, weighted subtree leaves a single gap.
        its large caption must not influence either measured dimension. */
        RECT marker = bounds;
        auto panel = Box::Column(7,
            {
                Box::Text(second, Box::TextFlow::Wrap).Width(90).Height(70),
                Box::Region(marker).Height(20),
            });
        auto collapsed = Box::Row(4,
            {
                Box::Control(first).Width(20),
                panel.Padding(8, 5).Flex(8).SetVisibility(Visibility::Gone),
                Box::Control(third, Visibility::Visible).Flex(),
            });
        const auto size = collapsed.Measure(100);
        assert(size.cx == 24 && size.cy == 0 && EqualRect(&marker, &bounds));
        wtl::ChildLayout next(host);
        collapsed.Arrange(next, bounds);
        assert(IsRectEmpty(&marker));
        next.Apply();
        assert(Shown(first) && !Shown(second) && Shown(third));
        Check(third, { 24, 0, 100, 30 });
        const auto hidden = Bounds(second);
        assert(IsRectEmpty(&hidden));
    }

    void CheckGroupVisibility(HWND host, HWND first, HWND second, HWND third) {
        RECT footer {};
        auto group = Box::Column(3,
            {
                Box::Control(first).Height(10),
                Box::Control(second, Visibility::Gone).Height(60),
                Box::Control(third, Visibility::Visible).Flex(),
                Box::Region(footer).Height(8),
            });

        /* changing the parent must not overwrite each child's own
        visibility or leave stale bounds after the group reappears. */
        for (auto state : { Visibility::Invisible, Visibility::Visible, Visibility::Gone, Visibility::Visible }) {
            group.SetVisibility(state);
            const auto size = group.Measure(100);
            assert(size.cy == (state == Visibility::Gone ? 0 : 24));
            wtl::ChildLayout layout(host);
            group.Arrange(layout, { 0, 0, 90, 50 });
            layout.Apply();
            assert(!Shown(second));
            assert(Shown(first) == (state == Visibility::Visible));
            assert(Shown(third) == (state == Visibility::Visible));
            if (state == Visibility::Gone) {
                assert(IsRectEmpty(&footer));
                const auto hidden = Bounds(third);
                assert(IsRectEmpty(&hidden));
            }
            else {
                Check(first, { 0, 0, 90, 10 });
                Check(third, { 0, 13, 90, 39 });
                assert(footer.top == 42 && footer.bottom == 50);
            }
        }
    }

    void CheckRounding(HWND host) {
        /* a narrow parent must never spend its entire width on gaps or
        shrink the middle child when a single pixel becomes available. */
        int previous[3] {};
        RECT first {}, second {}, third {};
        auto row = Box::Row(10,
            {
                Box::Region(first).Flex(),
                Box::Region(second).Flex(),
                Box::Region(third).Flex(),
            });

        for (int width = 0; width <= 80; ++width) {
            wtl::ChildLayout layout(host);
            row.Arrange(layout, { 0, 0, width, 20 });
            assert(first.left == 0 && first.right <= second.left);
            assert(second.right <= third.left && third.right == width);
            const int sizes[] { first.right, second.right - second.left, third.right - third.left };
            for (int i = 0; i < 3; ++i) {
                assert(sizes[i] >= previous[i]);
                assert(width < 3 || sizes[i] > 0);
                previous[i] = sizes[i];
            }
        }
    }
}

int main() {
    HWND host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 500, 300, nullptr, nullptr, nullptr, nullptr);
    auto child = [host]() {
        return CreateWindowW(L"STATIC", L"Hi", WS_CHILD, 0, 0, 1, 1, host, nullptr, nullptr, nullptr);
    };
    HWND first = child();
    HWND second = child();
    HWND third = child();
    assert(host && first && second && third);

    CheckWeights(host, first, second, third);
    CheckShortage(host, first, second);
    CheckMeasurement(host, first, second);
    CheckWrapping(host, first, second);
    CheckNesting(host, first, second, third);
    CheckVisibility(host, first, second, third);
    CheckGroupVisibility(host, first, second, third);
    CheckRounding(host);
    DestroyWindow(host);
}
