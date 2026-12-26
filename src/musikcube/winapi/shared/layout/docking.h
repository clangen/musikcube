#pragma once
#include "dock-guide.h"
#include "display-scale.h"
#include <string>
#include <utility>

namespace wtl {
    // A fixed-height bar reserves the outer edge of the available rectangle.
    // Give Remaining() to the next bar to stack bars on the same edge.
    struct DockBar {
        RECT area;
        int height;

        RECT Bounds(bool top) const {
            RECT result = area;
            const int extent = std::clamp<int>(height, 0, std::max(0L, area.bottom - area.top));
            if (top) {
                result.bottom = result.top + extent;
            }
            else {
                result.top = result.bottom - extent;
            }
            return result;
        }

        RECT Remaining(bool top) const {
            RECT result = area;
            if (top) {
                result.top = Bounds(true).bottom;
            }
            else {
                result.bottom = Bounds(false).top;
            }
            return result;
        }
    };

    // One per host. A preview returns the operation to apply on release.
    // Escape, capture loss and an invalid destination discard the operation.
    class Docking {
    public:
        using Drop = std::function<void()>;
        using Preview = std::function<Drop(HWND, DockGuide&, POINT)>;
        using Float = std::function<void(POINT)>;

        ~Docking() { Cancel(); }
        void Begin(HWND host, POINT pointer, Preview preview, Float floatOutside = {});
        bool Cancel();
        bool Resizing() const { return static_cast<bool>(this->resize); }

        // Splitters resize the live tree. Reapply the layout after each change
        // and once more after the frame leaves its resize preview.
        template<class Tree>
        void BeginResize(HWND host, POINT point, Tree& tree, Drop layout, Drop save = {}, int zoomPercent = 100) {
            const auto scale = DisplayScale::For(host, zoomPercent);
            const POINT start { scale.Logical(point.x), scale.Logical(point.y) };
            const auto axis = tree.ResizeDirectionAt(start);
            if (axis == ResizeAxis::None || !layout || !Capture(host)) {
                return;
            }
            // Once a pane reaches its minimum size the pointer can leave the
            // splitter. Keep the original hit point so reversing still works.
            StartResize(axis, [=, &tree, initial = tree](std::optional<POINT> pointer) {
                tree = initial;
                /* cancellation restores the snapshot before the frame
                leaves resize mode and arranges the final layout. */
                if (!pointer) {
                    return;
                }
                const POINT delta { scale.Logical(pointer->x) - start.x, scale.Logical(pointer->y) - start.y };
                tree.ResizeAt(start, delta);
                layout();
            });
            last = point;
            finishResize = layout;
            drop = std::move(save);
        }

        template<class Tree>
        static bool SplitterCursor(HWND host, POINT point, const Tree& tree, int zoomPercent = 100) {
            const auto scale = DisplayScale::For(host, zoomPercent);
            const auto axis = tree.ResizeDirectionAt({ scale.Logical(point.x), scale.Logical(point.y) });
            if (axis == ResizeAxis::None) {
                return false;
            }
            SetCursor(LoadCursor(nullptr, axis == ResizeAxis::Horizontal ? IDC_SIZEWE : IDC_SIZENS));
            return true;
        }

        // A floating window already has a native move loop. Forward its
        // positions in host coordinates and finish after WM_EXITSIZEMOVE.
        void TrackFloating(HWND host, POINT point, const Preview& preview);
        void FinishFloating();

        static Preview Bar(std::wstring title, DockBar bar, std::function<void(bool top)> apply, int zoomPercent = 100);

        // The tree and the original pane size are in logical coordinates.
        // Arrange the copy using the same constraints as the live layout.
        template<class Tree, class Item, class Arrange, class Apply>
        static Preview Pane(std::wstring title, const Tree& tree, Item item, SIZE size, Arrange arrange, Apply apply,
            int zoomPercent = 100) {
            return [=, &tree, title = std::move(title)](HWND host, DockGuide& guide, POINT point) -> Drop {
                const auto scale = DisplayScale::For(host, zoomPercent);
                const auto pixels = [&](RECT r) {
                    return RECT { scale.Pixels(r.left), scale.Pixels(r.top), scale.Pixels(r.right),
                        scale.Pixels(r.bottom) };
                };
                const POINT logical { scale.Logical(point.x), scale.Logical(point.y) };
                auto target = tree.Hit(logical);
                if (target == item) {
                    target.reset();
                }
                const RECT pane = target ? tree.Bounds(*target) : RECT {};
                std::optional<Tree> proposal;
                guide.Show(
                    host, point, title, pixels(pane), Tree::EdgeAt(pane, logical),
                    [&](DockEdge edge, bool root) -> RECT {
                        auto next = tree;
                        if (!(root ? next.MoveToRoot(item, edge, size)
                                   : target && next.Move(item, *target, edge, size))) {
                            return {};
                        }
                        arrange(next);
                        const auto bounds = pixels(next.Bounds(item));
                        if (!IsRectEmpty(&bounds)) {
                            proposal.emplace(std::move(next));
                        }
                        return bounds;
                    },
                    zoomPercent);
                if (!proposal) {
                    return {};
                }
                return [next = std::move(*proposal), apply]() mutable {
                    apply(std::move(next));
                };
            };
        }

    private:
        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        bool Capture(HWND host);
        using Resize = std::function<void(std::optional<POINT>)>;
        void StartResize(ResizeAxis axis, Resize move);
        void Move(POINT pointer);
        Resize resize;
        Drop finishResize;
        DockGuide guide;
        HWND frame = nullptr;
        POINT origin {}, last {};
        Preview preview;
        Float floatOutside;
        Drop drop;
        bool started = false;
    };
}
