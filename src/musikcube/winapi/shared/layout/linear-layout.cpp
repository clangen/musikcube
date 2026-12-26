#include "linear-layout.h"

#include <algorithm>
#include <string>
#include <utility>

namespace wtl {
    namespace {
        int Pixels(long long value) {
            return static_cast<int>(std::clamp<long long>(value, 0, INT_MAX));
        }

        SIZE MeasureCaption(HWND window, int wrapWidth = 0) {
            const int length = GetWindowTextLengthW(window);
            if (!length) {
                return {};
            }

            std::wstring caption(length + 1, L'\0');
            const int copied = GetWindowTextW(window, caption.data(), length + 1);
            HDC dc = GetDC(window);
            if (!dc) {
                return {};
            }

            auto font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
            auto previous = font ? SelectObject(dc, font) : nullptr;

            RECT bounds { 0, 0, wrapWidth, 0 };
            UINT flags = DT_CALCRECT | (wrapWidth ? DT_WORDBREAK : DT_SINGLELINE);
            if (GetWindowLongPtrW(window, GWL_STYLE) & SS_NOPREFIX) {
                flags |= DT_NOPREFIX;
            }
            DrawTextW(dc, caption.data(), copied, &bounds, flags);

            if (previous) {
                SelectObject(dc, previous);
            }
            ReleaseDC(window, dc);
            return { bounds.right, bounds.bottom };
        }

        /* divide what remains at each step. independently rounding the two
        edges can shrink a middle child as its parent grows by one pixel. */
        struct Shares {
            int Take(int part) {
                if (!this->weight || !part) {
                    return 0;
                }

                const int size = static_cast<int>((this->pixels * part + this->weight / 2) / this->weight);
                this->pixels -= size;
                this->weight -= part;
                return size;
            }

            long long pixels;
            long long weight;
        };
    }

    LinearLayout::LinearLayout(Kind kind)
    : kind(kind) {
    }

    LinearLayout LinearLayout::Row(int gap, std::vector<LinearLayout> children) {
        LinearLayout row(Kind::Row);
        row.gap = std::max(0, gap);
        row.children = std::move(children);
        return row;
    }

    LinearLayout LinearLayout::Column(int gap, std::vector<LinearLayout> children) {
        LinearLayout column(Kind::Column);
        column.gap = std::max(0, gap);
        column.children = std::move(children);
        return column;
    }

    LinearLayout LinearLayout::Control(HWND window, std::optional<Visibility> visibility) {
        LinearLayout control(Kind::Control);
        control.window = window;
        control.visibility = visibility;
        return control;
    }

    LinearLayout LinearLayout::Text(HWND window, TextFlow flow) {
        LinearLayout text(Kind::Text);
        text.window = window;
        text.flow = flow;
        return text;
    }

    LinearLayout LinearLayout::Region(RECT& bounds) {
        LinearLayout slot(Kind::Region);
        slot.region = &bounds;
        return slot;
    }

    LinearLayout& LinearLayout::SetVisibility(Visibility visibility) {
        this->visibility = visibility;
        return *this;
    }

    LinearLayout& LinearLayout::Width(int pixels) {
        return Width(pixels, pixels);
    }

    LinearLayout& LinearLayout::Width(int minimum, int maximum) {
        this->width.minimum = std::max(0, minimum);
        this->width.maximum = std::max(this->width.minimum, maximum);
        return *this;
    }

    LinearLayout& LinearLayout::Height(int pixels) {
        return Height(pixels, pixels);
    }

    LinearLayout& LinearLayout::Height(int minimum, int maximum) {
        this->height.minimum = std::max(0, minimum);
        this->height.maximum = std::max(this->height.minimum, maximum);
        return *this;
    }

    LinearLayout& LinearLayout::Padding(int horizontal, int vertical) {
        this->width.padding = std::max(0, horizontal);
        this->height.padding = std::max(0, vertical);
        return *this;
    }

    LinearLayout& LinearLayout::Flex(int value) {
        this->weight = std::max(1, value);
        return *this;
    }

    LinearLayout& LinearLayout::Align(Alignment value) {
        this->alignment = value;
        return *this;
    }

    LinearLayout::Dimension& LinearLayout::Along(Axis axis) {
        return axis == Axis::Horizontal ? this->width : this->height;
    }

    bool LinearLayout::StacksAlong(Axis axis) const {
        return axis == Axis::Horizontal ? this->kind == Kind::Row : this->kind == Kind::Column;
    }

    SIZE LinearLayout::Measure(int availableWidth) {
        if (this->visibility == Visibility::Gone) {
            return {};
        }

        /* the caller may shrink a window to the returned width. measure
        line breaks at that width so the returned height still fits. */
        MeasureWidths();
        this->width.extent = std::clamp(availableWidth, 0, this->width.desired);
        MeasureHeights();

        return { this->width.extent, this->height.desired };
    }

    void LinearLayout::MeasureWidths() {
        ForEachInLayout([](LinearLayout& child) {
            child.MeasureWidths();
        });

        const SIZE caption = this->kind == Kind::Text ? MeasureCaption(this->window) : SIZE {};
        this->height.desired = caption.cy;
        MeasureDimension(Axis::Horizontal, caption.cx);
    }

    void LinearLayout::MeasureHeights() {
        /* a narrower label can need another line. resolve widths before
        measuring heights so the next row moves down in the same frame. */
        Allocate(Axis::Horizontal);
        ForEachInLayout([](LinearLayout& child) {
            child.MeasureHeights();
        });

        int content = this->height.desired;
        if (this->kind == Kind::Text && this->flow == TextFlow::Wrap) {
            const int available = std::max(1, Pixels(this->width.extent - 2LL * this->width.padding));
            content = MeasureCaption(this->window, available).cy;
        }
        MeasureDimension(Axis::Vertical, content);
    }

    void LinearLayout::MeasureDimension(Axis axis, int content) {
        auto& dimension = Along(axis);
        long long required = 0;
        long long desired = content;

        /* siblings add their lengths along a row or column. across it, the
        largest child sets the size needed by the entire group. */
        const bool stacked = StacksAlong(axis);
        int count = 0;
        ForEachInLayout([&](LinearLayout& child) {
            const auto& size = child.Along(axis);
            if (stacked) {
                ++count;
                required += size.required;
                desired += size.desired;
            }
            else {
                required = std::max<long long>(required, size.required);
                desired = std::max<long long>(desired, size.desired);
            }
        });

        if (count > 1) {
            const auto spacing = 1LL * (count - 1) * this->gap;
            required += spacing;
            desired += spacing;
        }

        const auto padding = 2LL * dimension.padding;
        dimension.required = std::clamp(Pixels(required + padding), dimension.minimum, dimension.maximum);
        dimension.desired = std::clamp(Pixels(desired + padding), dimension.required, dimension.maximum);
    }

    void LinearLayout::Allocate(Axis axis) {
        if (this->children.empty()) {
            return;
        }

        const auto& parent = Along(axis);
        const int inset = std::min(parent.padding, parent.extent / 2);
        const int available = parent.extent - 2 * inset;

        if (StacksAlong(axis)) {
            Distribute(axis, inset, available);
        }
        else {
            ForEachInLayout([&](LinearLayout& child) {
                auto& size = child.Along(axis);
                const bool stretch = child.alignment == Alignment::Stretch;
                size.extent = std::min(available, stretch ? size.maximum : size.desired);
                const int slack = available - size.extent;
                size.offset = inset;
                if (child.alignment == Alignment::Center) {
                    size.offset += slack / 2;
                }
                else if (child.alignment == Alignment::End) {
                    size.offset += slack;
                }
            });
        }
    }

    void LinearLayout::Distribute(Axis axis, int inset, int available) {
        int count = 0;
        long long required = 0;
        long long desired = 0;
        ForEachInLayout([&](LinearLayout& child) {
            ++count;
            auto& size = child.Along(axis);
            size.extent = child.weight ? size.required : size.desired;
            required += size.required;
            desired += size.extent;
        });
        if (!count) {
            return;
        }

        /* in a tiny region leave room for the children before allocating
        gaps. shrink the gaps one pixel at a time. */
        const int gaps = count - 1;
        const long long spacing = std::min<long long>(std::max(0, available - count), 1LL * gaps * this->gap);
        const int space = available - static_cast<int>(spacing);

        /* give up preferred sizes before violating minimums. when even
        those cannot fit, shrink proportionally so no child overlaps. */
        if (space < desired) {
            const bool belowMinimum = space < required;
            Shares shares = belowMinimum ? Shares { space, required } : Shares { space - required, desired - required };

            ForEachInLayout([&](LinearLayout& child) {
                auto& size = child.Along(axis);
                if (belowMinimum) {
                    size.extent = shares.Take(size.required);
                }
                else {
                    size.extent = size.required + shares.Take(size.extent - size.required);
                }
            });
        }
        else {
            Grow(axis, space - static_cast<int>(desired));
        }

        int offset = inset;
        Shares separators { spacing, gaps };
        ForEachInLayout([&](LinearLayout& child) {
            auto& size = child.Along(axis);
            size.offset = offset;
            offset += size.extent + separators.Take(1);
        });
    }

    void LinearLayout::Grow(Axis axis, int extra) {
        /* a child that reaches its maximum returns the unused pixels to the
        other flexible siblings. each retry removes at least one candidate. */
        while (extra > 0) {
            Shares shares { extra, 0 };
            ForEachInLayout([&](LinearLayout& child) {
                const auto& size = child.Along(axis);
                if (size.extent < size.maximum) {
                    shares.weight += child.weight;
                }
            });
            if (!shares.weight) {
                return;
            }

            ForEachInLayout([&](LinearLayout& child) {
                auto& size = child.Along(axis);
                if (size.extent < size.maximum) {
                    const int growth = std::min(size.maximum - size.extent, shares.Take(child.weight));
                    size.extent += growth;
                    extra -= growth;
                }
            });
        }
    }

    void LinearLayout::Arrange(ChildLayout& layout, RECT bounds) {
        /* the host has already chosen the final width. use all of it
        when measuring wrapped text, even if the content could fit in less. */
        if (this->visibility != Visibility::Gone) {
            MeasureWidths();
            this->width.extent = std::clamp<int>(bounds.right - bounds.left, 0, this->width.maximum);
            MeasureHeights();
            this->height.extent = std::clamp<int>(bounds.bottom - bounds.top, 0, this->height.maximum);
        }

        Place(layout, { bounds.left, bounds.top }, {});
    }

    void LinearLayout::Place(ChildLayout& layout, POINT origin, std::optional<Visibility> inherited) {
        /* a hidden group hides all descendants without overwriting their
        individual choices for the next time the group becomes visible. */
        auto state = this->visibility;
        if (!state || inherited == Visibility::Gone ||
            (inherited == Visibility::Invisible && state != Visibility::Gone))
        {
            state = inherited;
        }
        const bool gone = state == Visibility::Gone;

        if (this->window) {
            layout.Place(this->window, origin.x, origin.y, this->width.extent, this->height.extent, state);
        }
        else if (this->region) {
            *this->region = gone
                ? RECT {}
                : RECT { origin.x, origin.y, origin.x + this->width.extent, origin.y + this->height.extent };
        }
        else {
            if (!gone) {
                Allocate(Axis::Vertical);
            }
            for (auto& child : this->children) {
                child.Place(layout, { origin.x + child.width.offset, origin.y + child.height.offset }, state);
            }
        }
    }
}
