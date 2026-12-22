#pragma once

#include "library-handles.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryService;
    namespace query {
        class TrackListQueryBase;
    }
} } }

namespace musik { namespace core { namespace ffi { namespace detail {
    mc_result QueryRemoteTracks(const musik::core::ffi::LibraryRequestContext& requestContext,
        const library::query::TrackPageQuery& query, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request);

    mc_result SearchRemoteTracks(const musik::core::ffi::LibraryRequestContext& requestContext,
        const library::query::TrackSearchQuery& query, mc_track_search_completion_fn completion, void* data,
        mc_request_id* request);

    mc_result ReadRemotePage(const musik::core::ffi::LibraryRequestContext& requestContext, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, size_t total);

    mc_result MakeOrderedResult(library::query::TrackListQueryBase& command, const library::Library::Shared& library,
        std::unique_ptr<mc_track_list>& output);
} } } }
