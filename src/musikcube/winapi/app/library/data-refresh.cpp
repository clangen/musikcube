#include "app/main-window.h"

void MainWindow::ApplyDataRefresh() {
    const auto changes = std::exchange(this->pendingRefresh, {});
    if (this->closing) {
        return;
    }

    /* playback may still be active while browsing a disconnected tab. */
    if (changes.playback) {
        this->UpdatePlayback();
    }
    if (changes.cover) {
        this->ReadCover();
    }
    if (!this->library) {
        return;
    }

    DataRefresh::View view;
    view.queue = this->navigation.showQueue;
    view.playlist = this->navigation.selectedPlaylist;
    if (view.queue && changes.queueMetadata) {
        const auto* server = FindServer(this->connections->Settings().remotes, this->connections->Active());
        view.serverQueue = server && server->controlPlayback;
    }
    if (changes.scan == DataRefresh::Scan::Progress) {
        const auto& pending = this->categorySelectionChanges;
        const bool selecting = std::any_of(pending.begin(), pending.end(), [](const auto& row) {
            return row.has_value();
        });
        view.allTracks = !selecting && !this->categories.Busy() && this->ShowingAllTracks();
        view.selectedTracks = this->trackList.control.GetSelectedCount() != 0;
    }
    if (changes.scan == DataRefresh::Scan::Finished || changes.rating) {
        this->previousAllTracks.reset();
    }
    if (changes.rating && !view.queue) {
        /* manually sorted rows have their own metadata snapshot. a smart
        playlist can gain or lose the rated track. */
        const auto* entry = this->navigation.FindPlaylist(view.playlist);
        view.ratingAffectsResult = view.playlist
            ? this->trackList.manualColumn >= 0 || (entry && entry->kind == MC_PLAYLIST_SMART)
            : this->trackList.sortColumn == TrackSortRows::RatingColumn;
    }

    const auto plan = changes.Resolve(view);
    if (plan.playlists) {
        this->RefreshPlaylists();
    }
    if (plan.categories) {
        this->RefreshCategories();
    }
    if (plan.queue != QueueRefresh::None) {
        this->RefreshQueue(plan.queue);
    }
    switch (plan.rows) {
        case DataRefresh::Rows::None:
            break;
        case DataRefresh::Rows::Metadata:
            if (this->trackList.window) {
                this->trackList.window->Clear();
                this->RequestVisible();
            }
            break;
        case DataRefresh::Rows::Refilter:
            this->ResolveCategoryFilters(true);
            break;
        case DataRefresh::Rows::Reload:
            this->ReloadRows();
            break;
        case DataRefresh::Rows::ScanProgress:
            this->RefreshTracks(0, TrackRefresh::ScanProgress);
            break;
    }
}

void MainWindow::ReloadRows(QueueRefresh queue) {
    if (this->navigation.showQueue) {
        this->RefreshQueue(queue);
    }
    else if (this->navigation.selectedPlaylist) {
        this->OpenSelectedPlaylist();
    }
    else {
        this->RefreshTracks();
    }
}

void MainWindow::ResolveCategoryFilters(bool invalidate) {
    this->categories.ResolveFilters(
        [this] {
            if (!this->closing && !this->navigation.showQueue && !this->navigation.selectedPlaylist) {
                this->RefreshFilters();
            }
        },
        invalidate);
}

void MainWindow::RefreshFilters(bool selectionUpdate) {
    this->RefreshCategories(selectionUpdate);
    this->RefreshTracks();
}
