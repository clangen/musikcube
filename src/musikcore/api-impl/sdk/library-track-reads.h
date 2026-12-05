#pragma once

#include "library-handles.h"
#include <functional>

namespace musik { namespace core { namespace library {
    class LocalLibraryService;
    namespace query {
        class TrackListQueryBase;
    }
} } }

namespace musik { namespace core { namespace ffi { namespace detail {
    using TrackPageCompletion = std::function<void(mc_result, mc_track_page*, const mc_error*, void*)>;
    mc_result QueryRemoteTracks(library::Library::Shared view, mc_context* context,
        const library::query::TrackPageQuery& query, TrackPageCompletion completion, void* data,
        mc_request_id* request, std::shared_ptr<const library::query::LibraryQueryScope> scope, const void* owner);

    using TrackSearchCompletion = std::function<void(mc_result, mc_track_list*, const mc_error*, void*)>;
    mc_result SearchRemoteTracks(library::Library::Shared view, mc_context* context,
        const library::query::TrackSearchQuery& query, TrackSearchCompletion completion,
        mc_request_id* request, std::shared_ptr<const library::query::LibraryQueryScope> scope, const void* owner);

    mc_result ReadRemotePage(library::Library::Shared view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner, size_t total);

    mc_result MakeOrderedResult(library::query::TrackListQueryBase& command, const library::Library::Shared& view,
        std::unique_ptr<mc_track_list>& output);
} } } }

namespace musik { namespace core { namespace library {
    mc_result HandleTrackRead(Library::Shared view, mc_context* context, const mc_library_request& envelope,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner);
    mc_result HandleTrackListQuery(Library::Shared view, mc_context* context, const mc_library_request& envelope,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner);
    LibraryBackendCopy CopyTrackBackendResult(const mc_library_request& envelope);
} } }
