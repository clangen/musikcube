#include "dock-tree.h"

DockTree::DockTree() {
    Reset(false, { 0, 1, 2 });
}

bool DockTree::Restore(const std::wstring& saved, bool& playbackTop) {
    if (!Deserialize(saved)) {
        return false;
    }

    // Older layouts could store Playback inside a split. Keep its nearest
    // top/bottom placement and collapse that branch without resetting siblings.
    auto locate = [&](auto&& self, const Node& node, bool top) -> void {
        if (!node.split) {
            if (node.item == DockItem::Playback) {
                playbackTop = top;
            }
            return;
        }

        self(self, *node.first, node.horizontal ? top : true);
        self(self, *node.second, node.horizontal ? top : false);
    };

    locate(locate, *root, playbackTop);
    Remove(DockItem::Playback);
    return true;
}

void DockTree::Reset(bool sourcesRight, const std::array<int, 3>& order) {
    constexpr int categoryShare = RatioScale / 3;
    constexpr int browserShare = 22 * RatioScale / 100;
    constexpr int sidebarShare = 17 * RatioScale / 100;

    const DockItem categories[] { DockItem::Genres, DockItem::Artists, DockItem::Albums };
    auto categoryRow = Split(true, categoryShare, Leaf(categories[order[0]]),
        Split(true, EqualShare, Leaf(categories[order[1]]), Leaf(categories[order[2]])));
    auto content = Split(false, browserShare, std::move(categoryRow), Leaf(DockItem::Tracks));


    this->root = sourcesRight ? Split(true, RatioScale - sidebarShare, std::move(content), Leaf(DockItem::Sources))
                              : Split(true, sidebarShare, Leaf(DockItem::Sources), std::move(content));
}

void DockTree::Arrange(RECT bounds, bool showGenres, bool browseVisible, int sourceWidth, SIZE equalizer) {
    HiddenPanes hidden;
    hidden.set(static_cast<size_t>(DockItem::Genres), !browseVisible || !showGenres);
    hidden.set(static_cast<size_t>(DockItem::Artists), !browseVisible);
    hidden.set(static_cast<size_t>(DockItem::Albums), !browseVisible);

    /* these are soft minimums. when the frame is too small the tree
    divides the available space without pushing panes offscreen. */
    this->ArrangeWithMinimums(bounds, hidden, [&](DockItem pane) {
        constexpr SIZE minimum { 156, 50 };
        if (pane == DockItem::Sources) {
            return SIZE { std::max<LONG>(minimum.cx, sourceWidth), minimum.cy };
        }
        if (pane == DockItem::Equalizer) {
            return SIZE { std::max(minimum.cx, equalizer.cx), std::max(minimum.cy, equalizer.cy) };
        }
        return minimum;
    });
}
