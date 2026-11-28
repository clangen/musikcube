#pragma once

#include <musikcore/library/LibraryView.h>
#include <musikcore/library.h>
#include <stop_token>

struct mc_track_page : musik::core::library::query::ProjectedTrackPage {};

struct mc_library {
    musik::core::library::LibraryView::Shared instance;
};

struct TrackResultData : musik::core::library::query::TrackSearchRows {
    std::vector<int64_t> playlistTrackIds;
    musik::core::library::LibraryView::Shared library;
};

struct mc_track_result {
    std::shared_ptr<const TrackResultData> data;
};

struct mc_track_ref {
    musik::core::library::LibraryView::Shared library;
    int64_t id;
};

struct mc_library_scope_snapshot {
    explicit mc_library_scope_snapshot(std::shared_ptr<const musik::core::library::LibraryScopeState::Value> value)
    : value(std::move(value)) {
        const auto& ids = this->value->SourceIds();
        this->sourceFilter.ids = ids && !ids->empty() ? ids->data() : nullptr;
        this->sourceFilter.count = ids ? ids->size() : 0;
        this->view.sources = ids ? &this->sourceFilter : nullptr;
    }

    std::shared_ptr<const musik::core::library::LibraryScopeState::Value> value;
    mc_library_source_filter sourceFilter = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
    mc_library_scope view = MC_LIBRARY_SCOPE_DEFAULT;
};

namespace musik { namespace core { namespace ffi {
    struct LibraryStatus;

    /* create the shared state behind a handle, choosing local or remote execution.
    existing results retain this instance when the app selects another library. */
    library::LibraryView::Shared CreateLibraryView(const std::shared_ptr<LibraryBackend>& library);

    /* read the selected library's current connection and configuration status. */
    LibraryStatus CaptureLibraryStatus(const std::shared_ptr<LibraryBackend>& library);

    /* open a consumer handle for a native library; also used by transport fixtures. */
#if defined(__GNUC__)
    __attribute__((visibility("default")))
#endif
    mc_result OpenLibraryHandle(const std::shared_ptr<LibraryBackend>& library, mc_library** out);
} } }
