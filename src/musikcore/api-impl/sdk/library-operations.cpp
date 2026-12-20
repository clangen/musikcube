#include "library-operations.h"
#include "managed-query-submit.h"
#include "library-track-reads.h"
#include "../common/primitives.h"
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/MovePlaylistRowsQuery.h>
#include <musikcore/library/query/RemovePlaylistRowsQuery.h>
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#include <musikcore/library/query/AlbumListQuery.h>
#include <musikcore/library/query/SourceListQuery.h>
#include <musikcore/library/query/SavePlaylistQuery.h>
#include <musikcore/library/query/DeletePlaylistQuery.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/library/LocalLibraryConstants.h>

namespace query = musik::core::library::query;
using namespace musik::core;
using namespace musik::core::ffi;

namespace {
    /* keeps list labels alive while their borrowed C views are delivered to
    the caller. the completed request owns this storage until its callback ends. */
    template<typename Entry> struct LibraryEntries {
        std::vector<std::string> names;
        std::vector<Entry> entries;
    };

    using SourceEntries = LibraryEntries<mc_library_source>;

    mc_result collectSources(query::SourceListQuery& command, std::unique_ptr<SourceEntries>& output) {
        auto list = std::make_unique<SourceEntries>();
        const auto& rows = command.GetResult();
        list->names.reserve(rows.size());
        list->entries.reserve(rows.size());
        for (const auto& row : rows) {
            const auto& label = list->names.emplace_back(row.label);
            list->entries.push_back({
                .id = row.id,
                .label = { .data = label.data(), .length = label.size() },
            });
        }
        output = std::move(list);
        return MC_OK;
    }

    using PlaylistEntries = LibraryEntries<mc_playlist_entry>;

    /* owns album titles and artist names behind the C callback's borrowed views.
    converting the whole result first keeps those strings stable during delivery. */
    struct AlbumEntries {
        std::vector<std::string> titles;
        std::vector<std::string> artists;
        std::vector<mc_album_entry> entries;
    };

    mc_result collectAlbums(query::AlbumListQuery& command, std::unique_ptr<AlbumEntries>& output) {
        auto albums = std::make_unique<AlbumEntries>();
        const auto result = command.GetResult();
        albums->titles.reserve(result->size());
        albums->artists.reserve(result->size());
        albums->entries.reserve(result->size());
        for (size_t i = 0; i < result->size(); ++i) {
            const auto& entry = result->at(i);
            const auto& title = albums->titles.emplace_back(entry.value);
            const auto& artist = albums->artists.emplace_back(query::AlbumText(entry, MC_TRACK_FIELD_ALBUM_ARTIST));
            albums->entries.push_back({
                .id = entry.id,
                .title = { .data = title.data(), .length = title.size() },
                .artist = { .data = artist.data(), .length = artist.size() },
                .thumbnail_id = query::AlbumInteger(entry, MC_TRACK_FIELD_THUMBNAIL_ID),
            });
        }
        output = std::move(albums);
        return MC_OK;
    }

    auto statusCallback(mc_library_completion_fn completion) {
        return [completion](mc_result result, bool* value, const mc_error* error, void* data) {
            const std::unique_ptr<bool> owned(value);
            completion(result, error, data);
        };
    }

    mc_result ratingResult(const query::SetTrackRatingQuery& command, std::unique_ptr<bool>&) {
        return command.ResultCode();
    }

    auto listPlaylistsCommand() {
        return std::make_shared<query::CategoryListQuery>(
            query::CategoryListQuery::MatchType::Substring, musik::core::library::constants::Playlists::TABLE_NAME);
    }

    mc_result collectPlaylists(query::CategoryListQuery& command, std::unique_ptr<PlaylistEntries>& output) {
        auto list = std::make_unique<PlaylistEntries>();
        const auto result = command.GetResult();
        list->names.reserve(result->size());
        list->entries.reserve(result->size());
        for (size_t i = 0; i < result->size(); ++i) {
            const auto& entry = result->at(i);
            const auto& name = list->names.emplace_back(entry.value);
            list->entries.push_back({
                .id = entry.id,
                .name = { .data = name.data(), .length = name.size() },
                .ownership = entry.sourceId ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL,
                .source_id = entry.sourceId.value_or(0),
            });
        }
        output = std::move(list);
        return MC_OK;
    }

    template<typename Entries, typename Completion> auto entriesCallback(Completion completion) {
        return [completion](mc_result status, Entries* list, const mc_error* error, void* data) {
            const std::unique_ptr<Entries> owned(list);
            completion(status, list ? list->entries.data() : nullptr, list ? list->entries.size() : 0, error, data);
        };
    }

    auto savePlaylistCommand(const LibraryService::Shared& library, int64_t id, const std::string& name,
        const std::vector<int64_t>& ids, bool append, std::optional<int32_t> owner = {})
    {
        if (append) {
            return query::SavePlaylistQuery::Append(library, id, ids);
        }
        return id ? query::SavePlaylistQuery::Replace(library, id, ids)
                  : query::SavePlaylistQuery::CreateOwned(library, name, ids, owner);
    }

    mc_result collectPlaylistId(query::SavePlaylistQuery& command, std::unique_ptr<int64_t>& output) {
        if (command.ResultCode() != MC_OK) {
            return command.ResultCode();
        }
        *output = std::max(int64_t { 0 }, command.GetPlaylistId());
        return MC_OK;
    }

    auto collectDeletedPlaylistId(int64_t id) {
        return [id](query::DeletePlaylistQuery& command, std::unique_ptr<int64_t>& output) {
            if (command.ResultCode() == MC_OK) {
                *output = id;
            }
            return command.ResultCode();
        };
    }

    auto playlistCallback(mc_playlist_write_completion_fn completion) {
        return [completion](mc_result status, int64_t* id, const mc_error* error, void* data) {
            const std::unique_ptr<int64_t> owned(id);
            completion(status, id ? *id : 0, error, data);
        };
    }

    std::shared_ptr<query::TrackListQueryBase> selectionCommand(const LibraryService::Shared& library,
        const std::string& category, const std::string& directory, int64_t id, query::TrackSortType order)
    {
        if (category.empty()) {
            return std::make_shared<query::DirectoryTrackListQuery>(directory);
        }
        /* the typed query binds extended metadata keys as values. */
        return std::make_shared<query::CategoryTrackListQuery>(category, id, "", order);
    }

}

namespace musik { namespace core { namespace ffi { namespace detail {
    mc_result MakeOrderedResult(query::TrackListQueryBase& command, const library::Library::Shared& instance,
        std::unique_ptr<mc_track_list>& output)
    {
        const auto& rows = command.GetResult();
        if (!valid_ids(rows.ids.data(), rows.ids.size()) || rows.albumStarts.size() != rows.ids.size() ||
            (!rows.playlistTrackIds.empty() && rows.playlistTrackIds.size() != rows.ids.size())) {
            return MC_ERROR_IO;
        }
        for (const auto& album : rows.albumDurations) {
            if (album.first >= rows.ids.size()) { return MC_ERROR_IO; }
        }
        auto result = std::make_shared<TrackListData>(rows.ids, instance, rows.albumStarts, rows.albumDurations, rows.playlistTrackIds);
        output.reset(new mc_track_list { std::move(result) });
        return MC_OK;
    }
} } } }

namespace musik { namespace core { namespace library {
    mc_result OpenPlaylist(const LibraryRequestContext& requestContext, int64_t id,
        mc_track_search_completion_fn callback, void* data, mc_request_id* request)
    {
        const auto instance = requestContext.library;
        auto command = std::make_shared<query::GetPlaylistQuery>(id);
        auto collect = [instance](auto& command, auto& output) {
            return ffi::detail::MakeOrderedResult(command, instance, output);
        };

        auto completion = ffi::detail::libraryCompletion("Open playlist", callback, data);

        return ffi::detail::readQuery<mc_track_list>(requestContext, command, collect, completion, request);
    }

    mc_result OpenSelection(const LibraryRequestContext& requestContext, std::string category, std::string directory,
        int64_t id, query::TrackSortType order, mc_track_search_completion_fn callback, void* data,
        mc_request_id* request)
    {
        const auto instance = requestContext.library;
        const auto command = selectionCommand(requestContext.library->Service(), category, directory, id, order);
        auto collect = [instance](auto& query, auto& output) {
            return ffi::detail::MakeOrderedResult(query, instance, output);
        };

        auto completion = ffi::detail::libraryCompletion(category.empty() ? "Open folder" : "Open category", callback, data);

        return ffi::detail::readQuery<mc_track_list>(requestContext.WithSourceFilter(), command, collect, completion, request);
    }

    mc_result ListAlbums(const LibraryRequestContext& requestContext, std::string filter,
        mc_album_list_completion_fn callback, void* data, mc_request_id* request)
    {
        auto command = std::make_shared<query::AlbumListQuery>(filter);
        auto completion = ffi::detail::libraryCompletion("List albums", entriesCallback<AlbumEntries>(callback), data);

        return ffi::detail::readQuery<AlbumEntries>(requestContext.WithSourceFilter(), command, collectAlbums, completion, request);
    }

    mc_result ListSources(const LibraryRequestContext& requestContext, mc_library_sources_completion_fn callback,
        void* data, mc_request_id* request)
    {
        auto command = std::make_shared<query::SourceListQuery>(requestContext.library->Service());
        auto completion = ffi::detail::libraryCompletion("List sources", entriesCallback<SourceEntries>(callback), data);

        return ffi::detail::readQuery<SourceEntries>(requestContext, command, collectSources, completion, request);
    }

    mc_result ListPlaylists(const LibraryRequestContext& requestContext, mc_playlist_list_completion_fn callback,
        void* data, mc_request_id* request)
    {
        auto command = listPlaylistsCommand();
        auto completion = ffi::detail::libraryCompletion("List playlists", entriesCallback<PlaylistEntries>(callback), data);

        return ffi::detail::readQuery<PlaylistEntries>(requestContext.WithSourceFilter(), command, collectPlaylists, completion, request);
    }

    mc_result SavePlaylist(const LibraryRequestContext& requestContext, int64_t id, std::string name,
        std::vector<int64_t> ids, bool append, mc_playlist_write_completion_fn callback, void* data,
        mc_request_id* request, std::optional<int32_t> owner)
    {
        auto command = savePlaylistCommand(requestContext.library->Service(), id, name, ids, append, owner);
        auto completion = ffi::detail::libraryCompletion(append ? "Add tracks to playlist" : "Save playlist", playlistCallback(callback), data);

        return ffi::detail::writeQuery<int64_t>(requestContext, command, collectPlaylistId, completion, request);
    }

    mc_result MovePlaylistRows(const LibraryRequestContext& requestContext, int64_t id, std::vector<size_t> rows,
        size_t destination, mc_playlist_write_completion_fn callback, void* data, mc_request_id* request)
    {
        auto command =
            std::make_shared<query::MovePlaylistRowsQuery>(requestContext.library->Service(), id, std::move(rows), destination);
        auto collect = [](query::MovePlaylistRowsQuery& query, std::unique_ptr<int64_t>& output) -> mc_result {
            if (query.ResultCode() != MC_OK) {
                return query.ResultCode();
            }
            *output = query.PlaylistId();
            return MC_OK;
        };

        auto completion = ffi::detail::libraryCompletion("Move playlist rows", playlistCallback(callback), data);

        return ffi::detail::writeQuery<int64_t>(requestContext, command, collect, completion, request);
    }

    mc_result RemovePlaylistRows(const LibraryRequestContext& requestContext, int64_t id, std::vector<size_t> rows,
        mc_playlist_write_completion_fn callback, void* data, mc_request_id* request)
    {
        auto command = std::make_shared<query::RemovePlaylistRowsQuery>(requestContext.library->Service(), id, std::move(rows));
        auto collect = [](query::RemovePlaylistRowsQuery& query, std::unique_ptr<int64_t>& output) -> mc_result {
            if (query.ResultCode() != MC_OK) {
                return query.ResultCode();
            }
            *output = query.PlaylistId();
            return MC_OK;
        };

        auto completion = ffi::detail::libraryCompletion("Remove playlist rows", playlistCallback(callback), data);

        return ffi::detail::writeQuery<int64_t>(requestContext, command, collect, completion, request);
    }

    mc_result RenamePlaylist(const LibraryRequestContext& requestContext, int64_t id, std::string name,
        mc_playlist_write_completion_fn callback, void* data, mc_request_id* request)
    {
        auto command = query::SavePlaylistQuery::Rename(requestContext.library->Service(), id, name);
        auto completion = ffi::detail::libraryCompletion("Rename playlist", playlistCallback(callback), data);

        return ffi::detail::writeQuery<int64_t>(requestContext, command, collectPlaylistId, completion, request);
    }

    mc_result DeletePlaylist(const LibraryRequestContext& requestContext, int64_t id,
        mc_playlist_write_completion_fn callback, void* data, mc_request_id* request)
    {
        auto command = std::make_shared<query::DeletePlaylistQuery>(requestContext.library->Service(), id);
        auto completion = ffi::detail::libraryCompletion("Delete playlist", playlistCallback(callback), data);

        return ffi::detail::writeQuery<int64_t>(requestContext, command, collectDeletedPlaylistId(id), completion, request);
    }

    mc_result SetTrackRating(const LibraryRequestContext& requestContext, int64_t id, uint32_t rating,
        mc_library_completion_fn callback, void* data, mc_request_id* request)
    {
        auto command = std::make_shared<query::SetTrackRatingQuery>(id, static_cast<int>(rating));
        auto completion = ffi::detail::libraryCompletion("Change track rating", statusCallback(callback), data);

        return ffi::detail::writeQuery<bool>(requestContext, command, ratingResult, completion, request);
    }
} } }
