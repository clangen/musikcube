#pragma once

#include <cstdint>
#include <set>

namespace appkit {
    /* only facts from one dispatch live here. a read already in flight belongs to its view. */
    class DataRefresh {
    public:
        enum class Sidebar { None, Playlists, All };
        enum class Rows { None, Metadata, Tracks, Filters, View };
        enum class Queue { None, Compare, Metadata, MetadataAndTotals };
        enum class View { Library, RatingOrder, Playlist, SmartPlaylist, LocalQueue, RemoteQueue };

        struct Plan {
            Sidebar sidebar = Sidebar::None;
            Rows rows = Rows::None;
            Queue queue = Queue::None;
            bool progress = false;
            bool transport = false;
            bool artwork = false;
        };

        void PlaybackChanged(bool trackOrTarget) {
            this->transport = true;
            this->artwork |= trackOrTarget;
        }

        void QueueChanged() { this->queue = true; }
        void QueueMetadataChanged() { this->queueMetadata = true; }
        void LibraryChanged() { this->library = {}; }
        void SidebarChanged() { this->library.sources = true; }
        void PlaylistsChanged() { this->library.playlists = true; }
        void ViewChanged() { this->library.view = true; }
        void FiltersResolved() { this->library.filters = true; }
        void ScanProgress() { this->library.progress = true; }
        void RatingChanged() { this->library.rating = true; }

        bool HasRatingChange() const { return this->library.rating; }
        bool HasSidebarChange() const { return this->library.sources || this->library.playlists; }

        void PlaylistContentsChanged(int64_t id) {
            this->PlaylistsChanged();
            this->library.contents.insert(id);
        }

        void ScanEnded(bool active) {
            /* the local queue can include tracks from any open library. */
            this->localScan = true;
            if (active) {
                this->SidebarChanged();
                this->ViewChanged();
            }
        }

        Plan Resolve(View view, int64_t playlist) const {
            Plan plan;
            plan.transport = this->transport;
            plan.artwork = this->artwork;
            const auto& changes = this->library;
            if (changes.sources) {
                plan.sidebar = Sidebar::All;
            }
            else if (changes.playlists) {
                plan.sidebar = Sidebar::Playlists;
            }

            if (view == View::LocalQueue || view == View::RemoteQueue) {
                if (view == View::LocalQueue && this->localScan) {
                    plan.queue = Queue::MetadataAndTotals;
                }
                else if (this->queueMetadata) {
                    plan.queue = Queue::Metadata;
                }
                else if (this->queue || this->artwork || changes.view) {
                    plan.queue = Queue::Compare;
                }
                return plan;
            }

            if (changes.view) {
                plan.rows = Rows::View;
            }
            else if (changes.filters && !playlist) {
                plan.rows = Rows::Filters;
            }
            else if (playlist && (changes.contents.count(playlist) || changes.contents.count(0))) {
                plan.rows = Rows::Tracks;
            }
            else if (changes.rating) {
                plan.rows = view == View::RatingOrder || view == View::SmartPlaylist ? Rows::Tracks : Rows::Metadata;
            }
            plan.progress = changes.progress && !playlist && !changes.view && !changes.filters;
            return plan;
        }

    private:
        struct LibraryChanges {
            std::set<int64_t> contents;
            bool sources = false;
            bool playlists = false;
            bool view = false;
            bool filters = false;
            bool progress = false;
            bool rating = false;
        };

        LibraryChanges library;
        bool transport = false;
        bool artwork = false;
        bool queue = false;
        bool queueMetadata = false;
        bool localScan = false;
    };
}
