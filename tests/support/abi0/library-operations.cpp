/* the ABI test runtime opens standalone libraries. operations that require a
managed library return the same unsupported result as a standalone library in production. */
#include <musikcore/api-impl/sdk/library-operations.h>
#include <musikcore/api-impl/sdk/library-track-reads.h>
#include <musikcore/api-impl/sdk/managed-query-submit.h>

musik::core::ffi::LibraryStatus musik::core::ffi::CaptureLibraryStatus(
    const LibraryService::Shared&, bool)
{
    musik::contract::Assert(false, "the ABI test runtime has no remote services");
    return {};
}

mc_result musik::core::ffi::OpenWritableLibrary(const char*, mc_library**) {
    return MC_ERROR_UNSUPPORTED;
}

namespace musik { namespace core { namespace library {
    bool Library::Matches(const LibraryService*) const {
        return false;
    }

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
