#pragma once
#include "shared/layout/dock-tree.h"

using wtl::DockEdge;

// The stored WtlDockPanes setting uses these IDs.
enum class DockItem { Sources, Genres, Artists, Albums, Tracks, Equalizer, Playback, Count };

using PaneTree = wtl::DockTree<DockItem, DockItem::Tracks, static_cast<size_t>(DockItem::Count)>;

class DockTree : public PaneTree {
public:
    DockTree();
    bool Restore(const std::wstring& saved, bool& playbackTop);
    void Reset(bool sourcesRight, const std::array<int, 3>& order);
    void Arrange(RECT bounds, bool showGenres, bool browseVisible, int sourceWidth = 0, SIZE equalizer = {});
};
