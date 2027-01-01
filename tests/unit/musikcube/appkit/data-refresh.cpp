#include "DataRefresh.h"

#include <cstdio>
#include <cstdlib>

namespace {
    using Batch = appkit::DataRefresh;
    using Queue = Batch::Queue;
    using Rows = Batch::Rows;
    using Sidebar = Batch::Sidebar;
    using View = Batch::View;

    void check(bool condition, const char* reason) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", reason);
            std::exit(EXIT_FAILURE);
        }
    }

    void playback() {
        Batch events;
        events.PlaybackChanged(false);
        auto plan = events.Resolve(View::LocalQueue, 0);
        check(plan.transport && !plan.artwork && plan.queue == Queue::None, "volume alone updates controls");
        events.PlaybackChanged(true);
        events.PlaybackChanged(false);
        plan = events.Resolve(View::Library, 0);
        check(plan.transport && plan.artwork && plan.rows == Rows::None && plan.sidebar == Sidebar::None,
            "track changes leave the library alone");
        check(events.Resolve(View::RemoteQueue, 0).queue == Queue::Compare, "a track change checks the queue");
    }

    void playlists() {
        Batch events;
        events.PlaylistsChanged();
        auto plan = events.Resolve(View::Playlist, 42);
        check(plan.sidebar == Sidebar::Playlists && plan.rows == Rows::None, "rename only reads playlists");
        events.PlaylistContentsChanged(41);
        check(events.Resolve(View::Playlist, 42).rows == Rows::None, "another playlist changed");
        events.PlaylistContentsChanged(42);
        events.PlaylistContentsChanged(42);
        events.PlaylistContentsChanged(43);
        check(events.Resolve(View::Playlist, 42).rows == Rows::Tracks, "both notification and acknowledgement");
        events.LibraryChanged();
        check(events.Resolve(View::Playlist, 42).rows == Rows::None, "same ID on a different tab");
        events.PlaylistContentsChanged(0);
        check(events.Resolve(View::SmartPlaylist, 42).rows == Rows::Tracks, "unknown playlist ID");
        check(events.Resolve(View::Library, 0).rows == Rows::None, "unknown ID outside a playlist");
    }

    void scans() {
        Batch events;
        events.ScanProgress();
        check(events.Resolve(View::Library, 0).progress, "committed batch");
        events.FiltersResolved();
        events.ScanEnded(true);
        events.ScanProgress();
        events.PlaylistsChanged();
        auto plan = events.Resolve(View::Library, 0);
        check(plan.sidebar == Sidebar::All && plan.rows == Rows::View && !plan.progress,
            "terminal wins over progress, resolved filters and playlist edits");
        check(events.Resolve(View::Playlist, 42).rows == Rows::View, "active scan reloads a playlist");
        events.PlaybackChanged(true);
        events.LibraryChanged();
        plan = events.Resolve(View::Library, 0);
        check(plan.artwork && plan.transport && !plan.progress && plan.rows == Rows::None &&
                plan.sidebar == Sidebar::None,
            "switching tabs drops browser work and keeps playback");
        check(events.Resolve(View::LocalQueue, 0).queue == Queue::MetadataAndTotals, "shared queue survives switch");

        Batch background;
        background.ScanEnded(false);
        check(background.Resolve(View::Library, 0).rows == Rows::None, "background scan leaves library alone");
        check(background.Resolve(View::RemoteQueue, 0).queue == Queue::None, "server owns its queue");
        background.QueueChanged();
        background.QueueMetadataChanged();
        check(background.Resolve(View::LocalQueue, 0).queue == Queue::MetadataAndTotals,
            "queue and rating notifications cannot suppress scan totals");
    }

    void ratings() {
        Batch events;
        events.RatingChanged();
        events.QueueMetadataChanged();
        check(events.Resolve(View::Library, 0).rows == Rows::Metadata, "keep ordinary library order");
        check(events.Resolve(View::Playlist, 42).rows == Rows::Metadata, "keep manual playlist membership");
        check(events.Resolve(View::RatingOrder, 0).rows == Rows::Tracks, "repeat rating search");
        check(events.Resolve(View::SmartPlaylist, 42).rows == Rows::Tracks, "refresh smart membership");
        events.LibraryChanged();
        check(events.Resolve(View::LocalQueue, 0).queue == Queue::Metadata, "rating leaves totals alone");
        check(events.Resolve(View::Library, 0).rows == Rows::None, "the other library keeps its metadata");
    }
}

int main() {
    playback();
    playlists();
    scans();
    ratings();
}
