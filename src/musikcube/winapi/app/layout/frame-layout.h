#pragma once
#include "shared/wtl-controls.h"
#include "dock-tree.h"
#include "shared/layout/child-layout.h"
#include "shared/layout/dock-splitters.h"
#include <array>

class TrackList;

class CategoryBrowser;

class PlaybackPanel;
struct ConnectionMessage;

struct FrameControls {
    HWND sourcePane, status, reconnect, editConnection, coverView, equalizer, equalizerHeading, visualizer;
    wtl::DockSplitters<DockTree>& splitters;
};

class FrameLayout {
public:
    static constexpr int ToolbarHeight = 34;
    static constexpr int PlaybackHeight = 62;
    static constexpr int HeadingHeight = 17;
    static constexpr int ListTextInset = 4;
    static constexpr int ListTextEndInset = 3;

    void LoadDocking();
    void ResetDocking();
    bool SaveDocking(bool includePanes) const;
    wtl::DockBar TabBar(HWND frame) const;
    wtl::DockBar PlaybackBar(HWND frame) const;
    RECT LibraryBounds(HWND frame) const;
    int Pixels(HWND frame, int logical) const;
    int Logical(HWND frame, int pixels) const;
    void Arrange(wtl::ChildLayout& layout, const FrameControls& controls, CategoryBrowser& categories,
        TrackList& trackList, PlaybackPanel& transport, bool browseVisible, bool showGenres, double coverReveal);
    void ArrangeDisconnected(wtl::ChildLayout& layout, const FrameControls& controls, PlaybackPanel& transport,
        double coverReveal, const ConnectionMessage& message);
    void ArrangeFloatingPlayback(wtl::ChildLayout& layout, int header, HWND coverView, HWND visualizer,
        PlaybackPanel& transport, double coverReveal);
    void ArrangeDockTree(DockTree& layout, CWindow frame, HWND equalizer, bool showGenres, bool browseVisible) const;
    DockTree tree;
    bool playbackFloating = false;
    int zoomPercent = 100;
    int sourceWidth = 0;
    bool sourcesRight = false, playbackTop = false, tabsBottom = false;

private:
    void ArrangePlayback(
        wtl::ChildLayout& layout, const FrameControls& controls, PlaybackPanel& transport, double coverReveal) const;
};
