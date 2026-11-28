#pragma once

#include "library-view.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryBackend;
    namespace query {
        class TrackListQueryBase;
    }
} } }

namespace musik { namespace core { namespace ffi { namespace detail {
    std::shared_ptr<const library::query::TrackReadBackend> OpenOrderedTrackReader(
        const std::shared_ptr<library::LocalLibraryBackend>& library);

    mc_result QueryRemoteTracks(library::LibraryView::Shared view, mc_context* context,
        const library::query::TrackPageQuery& query, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request);

    mc_result SearchRemoteTracks(library::LibraryView::Shared view, mc_context* context,
        const library::query::TrackSearchQuery& query, mc_track_search_completion_fn completion, void* data,
        mc_request_id* request);

    mc_result ReadRemotePage(library::LibraryView::Shared view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner, size_t total);

    mc_result MakeOrderedResult(library::query::TrackListQueryBase& command, const library::LibraryView::Shared& view,
        std::unique_ptr<mc_track_result>& output, const std::vector<int64_t>& playlistTrackIds = {});
} } } }
