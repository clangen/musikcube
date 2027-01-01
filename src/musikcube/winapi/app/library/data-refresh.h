#pragma once
#include <cstdint>

enum class QueueRefresh { None, Update, Rating, Scan, Reload, TabChange };

/* one dispatch can deliver both a write completion and its notification.
collect the changes, then decide once what the current view needs. */
struct DataRefresh {
    enum class Scan { None, Progress, Finished };
    enum class Rows { None, Metadata, Reload, Refilter, ScanProgress };

    struct View {
        bool queue = false;
        bool serverQueue = false;
        int64_t playlist = 0;
        bool allTracks = false;
        bool selectedTracks = false;
        bool ratingAffectsResult = false;
    };

    struct Plan {
        bool playlists = false;
        bool categories = false;
        Rows rows = Rows::None;
        QueueRefresh queue = QueueRefresh::None;
    };

    void ScanChanged(Scan event, bool active) {
        /* the local queue can include tracks from background libraries. */
        this->queueMetadata |= event == Scan::Finished;
        if (active && this->scan != Scan::Finished) {
            this->scan = event;
        }
    }

    void RatingChanged(bool sameCollection, bool showingQueue) {
        /* the same queue can remain visible across library switches. */
        this->rating |= sameCollection || showingQueue;
    }

    void PlaylistChanged(int64_t id, int64_t displayed) {
        /* smart rules can change the name and membership together. */
        this->playlists = true;
        if (id == displayed) {
            this->changedPlaylist = id;
        }
    }

    Plan Resolve(const View& view) const {
        const bool finished = this->scan == Scan::Finished;
        const bool progress = this->scan == Scan::Progress && view.allTracks;
        Plan plan;
        plan.playlists = this->playlists;
        plan.categories = progress || (finished && (view.queue || view.playlist));

        if (view.queue) {
            if (this->queueMetadata && !view.serverQueue) {
                plan.queue = QueueRefresh::Scan;
            }
            else if (this->rating) {
                plan.queue = QueueRefresh::Rating;
            }
            else if (this->queue) {
                plan.queue = QueueRefresh::Update;
            }
            return plan;
        }

        if (finished && !view.playlist) {
            plan.rows = Rows::Refilter;
        }
        else if (finished || (view.playlist && view.playlist == this->changedPlaylist) ||
            (this->rating && view.ratingAffectsResult))
        {
            plan.rows = Rows::Reload;
        }
        else if (progress && !view.selectedTracks) {
            plan.rows = Rows::ScanProgress;
        }
        else if (this->rating) {
            plan.rows = Rows::Metadata;
        }
        return plan;
    }

    Scan scan = Scan::None;
    bool playback = false;
    bool cover = false;
    bool queueMetadata = false;
    bool queue = false;
    bool playlists = false;
    bool rating = false;
    int64_t changedPlaylist = 0;
};
