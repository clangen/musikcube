/* the ABI test runtime opens standalone libraries. operations that require a
managed library return the same unsupported result as a standalone library in production. */
#include <musikcore/api-impl/sdk/library-operations.h>
#include <musikcore/api-impl/sdk/library-track-reads.h>
#include <musikcore/api-impl/sdk/managed-query-submit.h>
#include <musikcore/library/Indexer.h>

/* read-only libraries cannot enter the indexer. fail the test if an
unsupported request passes the capability check. */
namespace musik { namespace core {
    mc_result Indexer::AddPath(const std::string&) { std::abort(); }
    mc_result Indexer::RemovePath(const std::string&) { std::abort(); }
    mc_result Indexer::SetPaths(const char* const*, size_t) { std::abort(); }
    void Indexer::GetPaths(std::vector<std::string>&) { std::abort(); }
    mc_result Indexer::Schedule(mc_indexer_scan, runtime::Dispatcher::Completion) { std::abort(); }
    void Indexer::Cancel() { std::abort(); }
} }

musik::core::ffi::LibraryStatus musik::core::ffi::CaptureLibraryStatus(const LibraryService::Shared&) {
    musik::contract::Assert(false, "the ABI test runtime has no remote services");
    return {};
}

mc_result musik::core::ffi::OpenWritableLibrary(mc_context&, const char*, mc_library_access, mc_library**) {
    return MC_ERROR_UNSUPPORTED;
}

static mc_result rejectPredicateQuery(mc_request_id* request, bool valid) {
    if (request) {
        *request = 0;
    }
    return valid && request ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_library_get_track_predicate_query_schema_async(
    mc_context* context, const mc_library* library, const mc_playlist_owner*,
    mc_track_predicate_query_schema_fn completion, void*, mc_request_id* request)
{
    return rejectPredicateQuery(request, context && library && completion);
}

mc_result MC_CALL mc_library_open_track_predicate_query_async(
    mc_context* context, const mc_library* library, const mc_playlist_owner*,
    const mc_track_predicate_query* query, mc_track_search_completion_fn completion, void*, mc_request_id* request)
{
    return rejectPredicateQuery(request, context && library && query && completion);
}

mc_result MC_CALL mc_library_create_smart_playlist_async(
    mc_context* context, const mc_library* library, const mc_playlist_create_options* options,
    const mc_track_predicate_query* query, mc_playlist_write_completion_fn completion, void*, mc_request_id* request)
{
    return rejectPredicateQuery(request, context && library && options && query && completion);
}

mc_result MC_CALL mc_library_read_smart_playlist_definition_async(
    mc_context* context, const mc_library* library, int64_t id,
    mc_smart_playlist_definition_fn completion, void*, mc_request_id* request)
{
    return rejectPredicateQuery(request, context && library && id > 0 && completion);
}

mc_result MC_CALL mc_library_update_smart_playlist_async(
    mc_context* context, const mc_library* library, int64_t id, uint64_t revision,
    const mc_playlist_create_options* options, const mc_track_predicate_query* query,
    mc_playlist_write_completion_fn completion, void*, mc_request_id* request)
{
    return rejectPredicateQuery(request, context && library && id > 0 && revision && options && query && completion);
}

namespace musik { namespace core { namespace library {
    mc_result OpenPlaylist(const ffi::LibraryRequestContext&, int64_t, mc_track_search_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result OpenSelection(const ffi::LibraryRequestContext&, std::string, std::string, int64_t, query::TrackSortType,
        mc_track_search_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListSources(const ffi::LibraryRequestContext&, mc_library_sources_completion_fn, void*, mc_request_id*) {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListPlaylists(const ffi::LibraryRequestContext&, mc_playlist_list_completion_fn, void*, mc_request_id*) {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result SavePlaylist(const ffi::LibraryRequestContext&, int64_t, std::string, std::vector<int64_t>, bool,
        mc_playlist_write_completion_fn, void*, mc_request_id*, std::optional<int32_t>)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result MovePlaylistRows(const ffi::LibraryRequestContext&, int64_t, std::vector<size_t>, size_t,
        mc_playlist_write_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result RemovePlaylistRows(const ffi::LibraryRequestContext&, int64_t, std::vector<size_t>,
        mc_playlist_write_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result RenamePlaylist(const ffi::LibraryRequestContext&, int64_t, std::string,
        mc_playlist_write_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result DeletePlaylist(const ffi::LibraryRequestContext&, int64_t, mc_playlist_write_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result SetTrackRating(const ffi::LibraryRequestContext&, int64_t, uint32_t, mc_library_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListAlbums(const ffi::LibraryRequestContext&, std::string, mc_album_list_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ReadThumbnailAsync(const ffi::LibraryRequestContext&, int64_t, mc_thumbnail_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }
} } }

namespace musik { namespace core { namespace ffi { namespace detail {
    mc_result QueryRemoteTracks(const LibraryRequestContext&, const library::query::TrackPageQuery&,
        mc_track_query_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result SearchRemoteTracks(const LibraryRequestContext&, const library::query::TrackSearchQuery&,
        mc_track_search_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ReadRemotePage(const LibraryRequestContext&, std::vector<int64_t>, std::vector<std::string>,
        bool, mc_track_query_completion_fn, void*, mc_request_id*, size_t)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ScheduleLibraryQuery(const LibraryRequestContext&, Query,
        std::function<mc_result()>, Completion, mc_request_id*, RequestEffect)
    {
        return MC_ERROR_UNSUPPORTED;
    }
} } } }
