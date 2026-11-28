/* the ABI test runtime opens standalone catalogs. operations that require a
managed library return the same unsupported result as a standalone catalog in production. */
#include <musikcore/api-impl/sdk/library-operations.h>
#include <musikcore/api-impl/sdk/library-track-reads.h>
#include <musikcore/api-impl/sdk/managed-query-submit.h>

namespace musik { namespace core { namespace library {
    bool LibraryView::Matches(const LibraryBackend*) const {
        return false;
    }

    mc_result OpenPlaylist(const LibraryView&, mc_context*, int64_t, mc_track_search_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result OpenSelection(const LibraryView&, mc_context*, std::string, std::string, int64_t, query::TrackSortType,
        mc_track_search_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListSources(const LibraryView&, mc_context*, mc_library_sources_completion_fn, void*, mc_request_id*) {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListPlaylists(const LibraryView&, mc_context*, mc_playlist_list_completion_fn, void*, mc_request_id*) {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result SavePlaylist(const LibraryView&, mc_context*, int64_t, std::string, std::vector<int64_t>, bool,
        mc_playlist_write_completion_fn, void*, mc_request_id*, std::optional<int32_t>)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result MovePlaylistRows(const LibraryView&, mc_context*, int64_t, std::vector<size_t>, size_t,
        mc_playlist_write_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result RemovePlaylistRows(const LibraryView&, mc_context*, int64_t, std::vector<size_t>,
        mc_playlist_write_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result RenamePlaylist(const LibraryView&, mc_context*, int64_t, std::string,
        mc_playlist_write_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result DeletePlaylist(const LibraryView&, mc_context*, int64_t, mc_playlist_write_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result SetTrackRating(const LibraryView&, mc_context*, int64_t, uint32_t, mc_library_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ListAlbums(const LibraryView&, mc_context*, std::string, mc_album_list_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ReadThumbnailAsync(const LibraryView&, mc_context*, int64_t, mc_thumbnail_completion_fn,
        void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }
} } }

namespace musik { namespace core { namespace ffi { namespace detail {
    mc_result QueryRemoteTracks(library::LibraryView::Shared, mc_context*, const library::query::TrackPageQuery&,
        mc_track_query_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result SearchRemoteTracks(library::LibraryView::Shared, mc_context*, const library::query::TrackSearchQuery&,
        mc_track_search_completion_fn, void*, mc_request_id*)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ReadRemotePage(library::LibraryView::Shared, mc_context*, std::vector<int64_t>, std::vector<std::string>,
        bool, mc_track_query_completion_fn, void*, mc_request_id*, const void*, size_t)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    mc_result ScheduleManagedQuery(const library::LibraryView&, mc_context*, std::shared_ptr<library::query::QueryBase>,
        std::function<mc_result()>, RequestCompletion, void*, mc_request_id*, RequestEffect,
        std::shared_ptr<musik::core::library::LibraryScopeState>, const void*)
    {
        return MC_ERROR_UNSUPPORTED;
    }
} } } }
