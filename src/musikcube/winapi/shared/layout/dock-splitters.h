#pragma once

#include "child-layout.h"
#include "dock-tree.h"
#include "docking.h"
#include "controls/splitter.h"
#include <array>

namespace wtl {
    /* one native grip per possible split. the tree owns the sizes and
    the docking controller handles capture and the live resize preview. */
    template<class Tree> class DockSplitters {
    public:
        DockSplitters(Tree& tree, Docking& docking)
        : tree(tree)
        , docking(docking) {}

        void SetStyle(Splitter::Style style) {
            for (auto& divider : this->dividers) {
                divider.grip.SetStyle(style);
            }
        }

        /* mouse drags can arrange many times. persist the result only
        on release or after a single keyboard adjustment. */
        bool Create(
            HWND parent, const wchar_t* name, std::function<void()> arrange, std::function<void()> commit = {}) {
            if (!arrange) {
                return false;
            }

            auto drag = [this, parent, arrange, commit](POINT point) {
                this->docking.BeginResize(parent, point, this->tree, arrange, commit, this->zoomPercent);
            };
            for (auto& divider : this->dividers) {
                auto step = [this, arrange, commit, &divider](int delta) {
                    /* a keyboard step would persist the pending drag before
                    the user can cancel it with escape. */
                    if (this->docking.Resizing()) {
                        return;
                    }

                    if (this->tree.ResizeAt(divider.center, { delta, delta })) {
                        arrange();
                        if (commit) {
                            commit();
                        }
                    }
                };
                if (!divider.grip.CreateGrip(parent, name, drag, step)) {
                    return false;
                }
            }
            return true;
        }

        /* call after arranging the tree. the same grip can divide
        columns on one pass and rows on the next. */
        void Arrange(ChildLayout& batch, int zoomPercent = 100) {
            this->zoomPercent = zoomPercent;
            const auto scale = DisplayScale::For(batch.Parent(), zoomPercent);
            size_t index = 0;
            this->tree.ForEachSplitter([&](RECT gap, ResizeAxis axis) {
                auto& divider = this->dividers[index++];
                divider.center = { (gap.left + gap.right) / 2, (gap.top + gap.bottom) / 2 };
                divider.grip.SetDirection(
                    axis == ResizeAxis::Horizontal ? Splitter::Direction::Columns : Splitter::Direction::Rows);

                const int x = scale.Pixels(gap.left);
                const int y = scale.Pixels(gap.top);
                batch.Place(divider.grip.Window(), x, y, scale.Pixels(gap.right) - x, scale.Pixels(gap.bottom) - y,
                    Visibility::Visible);
            });

            HideFrom(batch, index);
        }

        /* a temporary empty view can cover the library without
        disturbing the user's saved split positions. */
        void Hide(ChildLayout& batch) { HideFrom(batch, 0); }

    private:
        struct Divider {
            Splitter grip;
            POINT center {};
        };

        void HideFrom(ChildLayout& batch, size_t index) {
            while (index < this->dividers.size()) {
                batch.Place(this->dividers[index++].grip.Window(), 0, 0, 0, 0, Visibility::Gone);
            }
        }

        Tree& tree;
        Docking& docking;
        int zoomPercent = 100;
        std::array<Divider, Tree::MaxSplitters> dividers;
    };
}
