#include "frame-layout.h"
#include "app/dialogs/dialogs.h"
#include "shared/layout/measure.h"
#include "shared/layout/display-scale.h"
#include "shared/layout/child-layout.h"
#include "app/library/category-browser.h"
#include "app/library/track-list.h"
#include "app/library/summary-bar.h"
#include "app/playback/playback-panel.h"
#include "shared/layout/linear-layout.h"
#include <algorithm>
#include "shared/text/encoding.h"
#include <musikcore/settings.hpp>
#include "app/playback/transport-layout.h"
#include "app/settings/theme-settings.h"

namespace {
    using Box = wtl::LinearLayout;
    using wtl::Visibility;

    constexpr int MinimumTracksWidth = 350;
    constexpr int FrameInset = 3;
    constexpr int StatusHeight = 26;
}

int FrameLayout::Pixels(HWND frame, int logical) const {
    return wtl::DisplayScale::For(frame, this->zoomPercent).Pixels(logical);
}

int FrameLayout::Logical(HWND frame, int pixels) const {
    return wtl::DisplayScale::For(frame, this->zoomPercent).Logical(pixels);
}

wtl::DockBar FrameLayout::TabBar(HWND frame) const {
    RECT bounds {};
    GetClientRect(frame, &bounds);
    return { bounds, Pixels(frame, ToolbarHeight) };
}

wtl::DockBar FrameLayout::PlaybackBar(HWND frame) const {
    return { TabBar(frame).Remaining(!this->tabsBottom), Pixels(frame, PlaybackHeight) };
}

/* the tab strip occupies the outside edge. a floating transport
returns its whole strip to the library, even while disconnected. */
RECT FrameLayout::LibraryBounds(HWND frame) const {
    const auto bar = PlaybackBar(frame);
    return this->playbackFloating ? bar.area : bar.Remaining(this->playbackTop);
}

void FrameLayout::ArrangeFloatingPlayback(wtl::ChildLayout& layout, int header, HWND coverView, HWND visualizer,
    PlaybackPanel& transport, double coverReveal) {
    const HWND host = layout.Parent();
    RECT bounds {};
    GetClientRect(host, &bounds);
    bounds.top = header;
    TransportLayout::Arrange(layout, bounds, wtl::DisplayScale::For(host, this->zoomPercent), coverView, visualizer,
        transport, coverReveal, TransportControlsFlipped());
}

void FrameLayout::ArrangePlayback(
    wtl::ChildLayout& layout, const FrameControls& controls, PlaybackPanel& transport, double coverReveal) const {
    if (!this->playbackFloating) {
        const HWND host = layout.Parent();
        const RECT bounds = PlaybackBar(host).Bounds(this->playbackTop);
        TransportLayout::Arrange(layout, bounds, wtl::DisplayScale::For(host, this->zoomPercent), controls.coverView,
            controls.visualizer, transport, coverReveal, TransportControlsFlipped());
    }
}

/* use the same logical bounds for a proposed drop and the live tree.
convert each edge once so adjacent controls agree at fractional DPI. */
void FrameLayout::ArrangeDockTree(
    DockTree& tree, CWindow frame, HWND equalizer, bool showGenres, bool browseVisible) const {
    const RECT area = LibraryBounds(frame);
    const int top = Logical(frame, area.top) + FrameInset;
    constexpr int side = 4;
    SIZE eq {};
    if (equalizer && tree.Contains(DockItem::Equalizer)) {
        const auto minimum = EqualizerMinimum(equalizer);
        /* round outward so scaling the edges independently cannot trim a label. */
        eq.cx = Logical(frame, minimum.cx) + 1;
        eq.cy = HeadingHeight + Logical(frame, minimum.cy) + 1;
    }
    tree.Arrange({ side, top, std::max(side, Logical(frame, area.right) - side),
                     std::max(top, Logical(frame, area.bottom) - FrameInset) },
        showGenres, browseVisible, this->sourceWidth, eq);
}

void FrameLayout::Arrange(wtl::ChildLayout& layout, const FrameControls& controls, CategoryBrowser& categories,
    TrackList& trackList, PlaybackPanel& transport, bool browseVisible, bool showGenres, double coverReveal) {
    const HWND frame = layout.Parent();
    ArrangeDockTree(this->tree, frame, controls.equalizer, showGenres, browseVisible);
    const auto scale = wtl::DisplayScale::For(frame, this->zoomPercent);
    const auto bounds = [&](DockItem item) {
        const RECT r = this->tree.Bounds(item);
        return RECT { scale.Pixels(r.left), scale.Pixels(r.top), scale.Pixels(r.right), scale.Pixels(r.bottom) };
    };

    /* hidden and floating panes leave no gap. the layout batch ignores
    controls that have been reparented to a floating window. */
    const auto sources = bounds(DockItem::Sources);
    Box::Control(controls.sourcePane, IsRectEmpty(&sources) ? Visibility::Gone : Visibility::Visible)
        .Arrange(layout, sources);

    const auto pane = [&](DockItem item, HWND heading, HWND content) {
        const RECT area = bounds(item);
        if (IsRectEmpty(&area)) {
            layout.Hide(heading);
            layout.Hide(content);
            return;
        }
        Box::Column(0,
            {
                Box::Control(heading, Visibility::Visible).Height(scale.Pixels(HeadingHeight)),
                Box::Control(content, Visibility::Visible).Flex(),
            })
            .Arrange(layout, area);
    };
    pane(DockItem::Genres, categories.genreHeading, categories.genres);
    pane(DockItem::Artists, categories.artistHeading, categories.artists);
    pane(DockItem::Albums, categories.albumHeading, categories.albums);
    pane(DockItem::Equalizer, controls.equalizerHeading, controls.equalizer);

    const RECT tracks = bounds(DockItem::Tracks);
    Box::Column(scale.Pixels(4),
        {
            Box::Control(controls.status, Visibility::Visible).Height(scale.Pixels(StatusHeight)),
            Box::Control(trackList.control, Visibility::Visible).Flex(),
        })
        .Arrange(layout, tracks);

    controls.splitters.Arrange(layout, this->zoomPercent);
    ArrangePlayback(layout, controls, transport, coverReveal);
    layout.Apply();

    /* fitting all the columns during a drag forces a second repaint
    of the list for each movement. wait for the final size. */
    if (!layout.Resizing()) {
        const int scroll = GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(frame));
        trackList.FitColumns(
            std::max<int>(scale.Pixels(MinimumTracksWidth), tracks.right - tracks.left - scroll - scale.Pixels(4)));
    }
}

void FrameLayout::ArrangeDisconnected(wtl::ChildLayout& layout, const FrameControls& controls, PlaybackPanel& transport,
    double coverReveal, const ConnectionMessage& message) {
    const HWND frame = layout.Parent();
    const RECT body = LibraryBounds(frame);
    ArrangePlayback(layout, controls, transport, coverReveal);

    /* keep the message centered even while the connection actions are hidden. */
    constexpr int HorizontalInset = 24;
    constexpr int VerticalPadding = 7;
    constexpr int ButtonPadding = 12;
    constexpr int ButtonGap = 14;
    const int inset = Pixels(frame, HorizontalInset);
    const int width = std::max(1L, body.right - 2 * inset);
    const int gap = Pixels(frame, ButtonGap);
    const auto button = [&](HWND control) {
        return Box::Text(control).Padding(Pixels(frame, ButtonPadding), Pixels(frame, VerticalPadding));
    };
    auto actions = Box::Row(Pixels(frame, 8), { button(controls.reconnect), button(controls.editConnection) });
    actions.SetVisibility(message.connecting ? Visibility::Invisible : Visibility::Visible);
    const auto size = actions.Measure(width);
    const int room = std::max(0L, body.bottom - body.top - 2 * (gap + size.cy));
    const int height = std::min(room, message.Height(controls.status, width));
    const int y = body.top + (body.bottom - body.top - height) / 2;
    layout.Place(controls.status, inset, y, width, height, Visibility::Visible);
    const auto left = (body.right - size.cx) / 2;
    const int top = y + height + gap;
    actions.Arrange(layout, { left, top, left + size.cx, top + size.cy });
    layout.Apply();
}

void FrameLayout::ResetDocking() {
    this->sourcesRight = false;
    this->playbackTop = false;
    this->tabsBottom = false;
    this->playbackFloating = false;
    this->tree.Reset(false, { 0, 1, 2 });
}

namespace {
    namespace api = musik::core::api;
    constexpr auto SourcesRightKey = "WtlDockSourcesRight";
    constexpr auto TabsBottomKey = "WtlDockTabsBottom";
    constexpr auto PlaybackTopKey = "WtlDockPlaybackTop";
    constexpr auto CategoryOrderKeys =
        std::array { "WtlDockCategoryFirst", "WtlDockCategorySecond", "WtlDockCategoryThird" };
    constexpr auto PanesKey = "WtlDockPanes";
}

void FrameLayout::LoadDocking() {
    this->ResetDocking();

    try {
        const api::Settings settings(MC_SETTINGS_APPLICATION);
        const std::array order { settings.GetInt(CategoryOrderKeys[0], 0), settings.GetInt(CategoryOrderKeys[1], 1),
            settings.GetInt(CategoryOrderKeys[2], 2) };
        const bool sourcesRight = settings.GetBool(SourcesRightKey);
        const bool playbackTop = settings.GetBool(PlaybackTopKey);
        const auto saved = settings.GetString(PanesKey);

        this->sourcesRight = sourcesRight;
        this->playbackTop = playbackTop;
        this->tabsBottom = settings.GetBool(TabsBottomKey);
        auto sorted = order;
        std::sort(sorted.begin(), sorted.end());

        this->tree.Reset(this->sourcesRight, sorted == std::array { 0, 1, 2 } ? order : std::array { 0, 1, 2 });
        if (!saved.empty()) {
            this->tree.Restore(wtl::Wide(saved), this->playbackTop);
        }
    }
    catch (const api::Error&) {
        // Keep the stock layout if the settings provider is unavailable.
    }
}

bool FrameLayout::SaveDocking(bool includePanes) const {
    try {
        api::Settings settings(MC_SETTINGS_APPLICATION);
        // Floating panes are absent from the tree. Save the independent tab
        // preference without replacing the complete layout in that case.
        settings.SetBool(TabsBottomKey, tabsBottom);
        if (!includePanes) {
            return settings.Save() == MC_OK;
        }
        const auto panes = wtl::Utf8(this->tree.Serialize());
        settings.Write({
            api::Setting(SourcesRightKey, this->sourcesRight),
            api::Setting(PlaybackTopKey, this->playbackTop),
            api::Setting(PanesKey, std::string_view(panes)),
        });

        return settings.Save() == MC_OK;
    }
    catch (const api::Error&) {
        return false;
    }
}
