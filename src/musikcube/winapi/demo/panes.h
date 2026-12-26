#pragma once

#include "controls/splitter.h"
#include "layout/display-scale.h"
#include "layout/linear-layout.h"

/* the sizing example has a fixed sidebar and two panes that grow together.
the host decides what goes in those three slots. */
class DemoPanes {
public:
    DemoPanes(int sidebarWidth, double upperFraction)
    : columns(wtl::Splitter::Fixed(wtl::Splitter::Direction::Columns, sidebarWidth))
    , rows(wtl::Splitter::Proportional(wtl::Splitter::Direction::Rows, upperFraction)) {}

    bool Create(HWND parent, std::function<void()> arrange) {
        return this->columns.Create(parent, L"Sidebar width", arrange) &&
            this->rows.Create(parent, L"Upper pane height", arrange);
    }

    bool CancelDrag() { return this->columns.CancelDrag() || this->rows.CancelDrag(); }

    void Arrange(wtl::ChildLayout& batch, RECT bounds, int minimumContent, int minimumRow, wtl::LinearLayout sidebar,
        wtl::LinearLayout upper, wtl::LinearLayout lower) {
        using Box = wtl::LinearLayout;
        const auto scale = wtl::DisplayScale::For(batch.Parent());
        const int grip = scale.Pixels(14);
        const int width =
            this->columns.Position(bounds.right - bounds.left - grip, scale.Pixels(110), scale.Pixels(minimumContent));
        const int height =
            this->rows.Position(bounds.bottom - bounds.top - grip, scale.Pixels(minimumRow), scale.Pixels(minimumRow));

        auto right = Box::Column(0,
            {
                upper.Height(height),
                Box::Control(this->rows.Window()).Height(grip),
                lower.Flex(),
            });

        auto body = Box::Row(0,
            {
                sidebar.Width(width),
                Box::Control(this->columns.Window()).Width(grip),
                right.Flex(),
            });
        body.Arrange(batch, bounds);
    }

private:
    wtl::Splitter columns;
    wtl::Splitter rows;
};
