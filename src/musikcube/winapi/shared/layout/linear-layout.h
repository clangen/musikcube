#pragma once

#include "child-layout.h"
#include <climits>
#include <optional>
#include <vector>

namespace wtl {
    /* all controls share a parent. groups own their children by value.
    keep the window handles and output rectangles valid through `Arrange()`.
    supply sizes in device pixels. */
    class LinearLayout {
    public:
        enum class Alignment { Stretch, Start, Center, End };
        enum class TextFlow { SingleLine, Wrap };

        static LinearLayout Row(int gap, std::vector<LinearLayout> children);
        static LinearLayout Column(int gap, std::vector<LinearLayout> children);

        /* `Control()` takes the size its parent assigns. `Text()` also
        measures the current caption in the control's font. */
        static LinearLayout Control(HWND window, std::optional<Visibility> visibility = {});
        static LinearLayout Text(HWND window, TextFlow flow = TextFlow::SingleLine);

        /* reserve space for another layout system, such as a tab strip or
        splitter. `Arrange()` writes the bounds before `ChildLayout::Apply()`. */
        static LinearLayout Region(RECT& bounds);

        /* invisible keeps the assigned space. gone removes the entire
        subtree and its gaps. omit visibility to preserve the window style. */
        LinearLayout& SetVisibility(Visibility visibility);

        /* a single argument fixes the dimension. two arguments bound it. */
        LinearLayout& Width(int pixels);
        LinearLayout& Width(int minimum, int maximum);

        LinearLayout& Height(int pixels);
        LinearLayout& Height(int minimum, int maximum);

        /* padding on each side of a group or measured caption. */
        LinearLayout& Padding(int horizontal, int vertical);

        /* `Flex()` shares spare space along the parent's main axis.
        `Align()` controls the other axis, e.g. vertical alignment in a row. */
        LinearLayout& Flex(int weight = 1);
        LinearLayout& Align(Alignment alignment);

        /* query the desired size without moving windows or writing regions.
        wrapped captions contribute the height needed at the assigned width. */
        SIZE Measure(int availableWidth);

        /* measure the current contents and queue all leaves in one batch.
        the caller applies it once, along with any other sibling controls. */
        void Arrange(ChildLayout& layout, RECT bounds);

    private:
        enum class Kind { Row, Column, Control, Text, Region };
        enum class Axis { Horizontal, Vertical };

        struct Dimension {
            int minimum = 0;
            int maximum = INT_MAX;
            int padding = 0;

            /* recomputed on every pass. the effective minimum includes
            requirements from descendants, subject to this node's maximum. */
            int required = 0;
            int desired = 0;
            int offset = 0;
            int extent = 0;
        };

        explicit LinearLayout(Kind kind);

        Dimension& Along(Axis axis);
        bool StacksAlong(Axis axis) const;

        /* gone children still need to be hidden during placement. skip
        them only for measuring and dividing the available space. */
        template<class Visit> void ForEachInLayout(Visit visit) {
            for (auto& child : this->children) {
                if (child.visibility != Visibility::Gone) {
                    visit(child);
                }
            }
        }

        void MeasureWidths();
        void MeasureHeights();
        void MeasureDimension(Axis axis, int content);

        void Allocate(Axis axis);
        void Distribute(Axis axis, int inset, int available);
        void Grow(Axis axis, int extra);
        void Place(ChildLayout& layout, POINT origin, std::optional<Visibility> inherited);

        Kind kind;
        std::vector<LinearLayout> children;
        int gap = 0;
        int weight = 0;
        Alignment alignment = Alignment::Stretch;
        Dimension width;
        Dimension height;

        HWND window = nullptr;
        std::optional<Visibility> visibility;
        RECT* region = nullptr;
        TextFlow flow = TextFlow::SingleLine;
    };
}
