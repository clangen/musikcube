#pragma once

#include "library-handles.h"

namespace musik { namespace core { namespace library {
    mc_result ReadPageNow(const LibraryView& view, const query::TrackPageQuery& query, query::ProjectedTrackPage& page,
        const std::atomic_bool& canceled);

    mc_result QueryTracks(const LibraryView& view, mc_context* context, const query::TrackPageQuery& query,
        mc_track_query_completion_fn completion, void* data, mc_request_id* request);

    mc_result Search(const LibraryView& view, mc_context* context, const query::TrackSearchQuery& query,
        mc_track_search_completion_fn completion, void* data, mc_request_id* request);

    mc_result ReadPage(const LibraryView& view, mc_context* context, std::vector<int64_t> ids,
        std::vector<std::string> fields, bool keepMissing, mc_track_query_completion_fn completion, void* data,
        mc_request_id* request, const void* owner = nullptr, size_t total = 0);

    mc_result OpenPlaylist(const LibraryView& view, mc_context* context, int64_t playlistId,
        mc_track_search_completion_fn completion, void* data, mc_request_id* request);

    mc_result OpenSelection(const LibraryView& view, mc_context* context, std::string category, std::string directory,
        int64_t id, query::TrackSortType order, mc_track_search_completion_fn completion, void* data,
        mc_request_id* request);

    mc_result ListSources(const LibraryView& view, mc_context* context, mc_library_sources_completion_fn completion,
        void* data, mc_request_id* request);

    mc_result ListPlaylists(const LibraryView& view, mc_context* context, mc_playlist_list_completion_fn completion,
        void* data, mc_request_id* request);

    mc_result SavePlaylist(const LibraryView& view, mc_context* context, int64_t playlistId, std::string name,
        std::vector<int64_t> trackIds, bool append, mc_playlist_write_completion_fn completion, void* data,
        mc_request_id* request, std::optional<int32_t> owner = {});

    mc_result MovePlaylistRows(const LibraryView& view, mc_context* context, int64_t playlistId,
        std::vector<size_t> rows, size_t destination, mc_playlist_write_completion_fn completion, void* data,
        mc_request_id* request);

    mc_result RemovePlaylistRows(const LibraryView& view, mc_context* context, int64_t playlistId,
        std::vector<size_t> rows, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request);

    mc_result RenamePlaylist(const LibraryView& view, mc_context* context, int64_t playlistId, std::string name,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request);

    mc_result DeletePlaylist(const LibraryView& view, mc_context* context, int64_t playlistId,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request);

    mc_result SetTrackRating(const LibraryView& view, mc_context* context, int64_t trackId, uint32_t rating,
        mc_library_completion_fn completion, void* data, mc_request_id* request);

    mc_result ListCategoryFields(const LibraryView& view, mc_context* context,
        mc_category_fields_completion_fn completion, void* data, mc_request_id* request);

    mc_result QueryCategories(const LibraryView& view, mc_context* context, std::string field, std::string filter,
        mc_track_search_mode mode, std::string search, mc_track_search_mode trackMode,
        std::vector<std::pair<std::string, int64_t>> selections, int64_t anchor, size_t offset, size_t limit,
        mc_category_page_completion_fn completion, void* data, mc_request_id* request);

    mc_result ListAlbums(const LibraryView& view, mc_context* context, std::string filter,
        mc_album_list_completion_fn completion, void* data, mc_request_id* request);

    mc_result ReadThumbnailAsync(const LibraryView& view, mc_context* context, int64_t id,
        mc_thumbnail_completion_fn completion, void* data, mc_request_id* request);

    mc_result ReadThumbnail(const LibraryView& view, int64_t id, std::vector<uint8_t>& bytes, std::stop_token canceled);

} } }
