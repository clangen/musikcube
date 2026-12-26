#include "layout/child-layout.h"
#undef NDEBUG
#include <cassert>

namespace {
    RECT ChildBounds(HWND parent, HWND child) {
        RECT bounds {};
        GetWindowRect(child, &bounds);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&bounds), 2);
        return bounds;
    }

    bool HasVisibleStyle(HWND child) {
        return (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
    }
}

int main() {
    /* keep the host hidden so the test can run without a visible desktop.
    WM_SETREDRAW can independently change the children's WS_VISIBLE bits. */
    using wtl::Visibility;
    HWND host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 400, 300, nullptr, nullptr, nullptr, nullptr);
    assert(host);

    HWND first =
        CreateWindowW(L"STATIC", nullptr, WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, host, nullptr, nullptr, nullptr);
    HWND second = CreateWindowW(L"STATIC", nullptr, WS_CHILD, 0, 0, 10, 10, host, nullptr, nullptr, nullptr);
    HWND nested = CreateWindowW(L"STATIC", nullptr, WS_CHILD, 1, 1, 8, 8, first, nullptr, nullptr, nullptr);
    assert(first && second && nested);

    const RECT before = ChildBounds(host, first);
    const RECT inner = ChildBounds(first, nested);
    wtl::ChildLayout layout(host);
    layout.Place(first, 20, 30, 100, 80);
    layout.Place(second, 120, 30, 100, 80, Visibility::Visible);
    layout.Place(nested, 0, 0, 50, 50);

    /* queueing must leave the current frame intact until `Apply()`. */
    RECT current = ChildBounds(host, first);
    assert(EqualRect(&before, &current));
    assert(!HasVisibleStyle(second));

    layout.Apply();
    const RECT expected { 20, 30, 120, 110 };
    current = ChildBounds(host, first);
    assert(EqualRect(&expected, &current));
    assert(HasVisibleStyle(first) && HasVisibleStyle(second));

    /* a sibling pass must leave children of another parent alone. */
    current = ChildBounds(first, nested);
    assert(EqualRect(&inner, &current));

    wtl::ChildLayout hide(host);
    hide.Place(first, 20, 30, 100, 80, Visibility::Invisible);
    hide.Place(second, 30, 30, 150, 80);
    hide.Apply();
    assert(!HasVisibleStyle(first) && HasVisibleStyle(second));
    current = ChildBounds(host, first);
    assert(EqualRect(&expected, &current));

    /* a collapsed child occupies no space. assigning bounds again
    without an explicit visibility must keep it hidden. */
    wtl::ChildLayout collapse(host);
    collapse.Place(first, 20, 30, 100, 80, Visibility::Gone);
    collapse.Apply();
    current = ChildBounds(host, first);
    assert(!HasVisibleStyle(first));
    assert(current.left == current.right && current.top == current.bottom);

    wtl::ChildLayout restore(host);
    restore.Place(first, 20, 30, 100, 80);
    restore.Apply();
    current = ChildBounds(host, first);
    assert(!HasVisibleStyle(first) && EqualRect(&expected, &current));

    wtl::ChildLayout show(host);
    show.Place(first, 20, 30, 100, 80, Visibility::Visible);
    show.Apply();
    assert(HasVisibleStyle(first));

    /* a pane omitted from the tree can keep its native geometry. */
    wtl::ChildLayout omit(host);
    omit.Hide(first);
    omit.Hide(nested);
    omit.Hide(nullptr);
    assert(HasVisibleStyle(first));
    omit.Apply();
    current = ChildBounds(host, first);
    assert(!HasVisibleStyle(first) && EqualRect(&expected, &current));
    current = ChildBounds(first, nested);
    assert(EqualRect(&inner, &current));

    assert(!layout.Resizing());
    DestroyWindow(host);
}
