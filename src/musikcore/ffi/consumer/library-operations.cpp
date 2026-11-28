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

    auto deliverStatus(mc_library_completion_fn completion) {
        return [completion](mc_result result, bool* value, const mc_error* error, void* data) {
            const std::unique_ptr<bool> owned(value);
            completion(result, error, data);
        };
    }

    mc_result commandSucceeded(const query::QueryBase&, std::unique_ptr<bool>&) {
        return MC_OK;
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
                .ownership = static_cast<uint32_t>(entry.sourceId ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL),
                .source_id = entry.sourceId.value_or(0),
            });
        }
        output = std::move(list);
        return MC_OK;
    }

    template<typename Entries, typename Completion> auto deliverEntries(Completion completion) {
        return [completion](mc_result status, Entries* list, const mc_error* error, void* data) {
            const std::unique_ptr<Entries> owned(list);
            completion(status, list ? list->entries.data() : nullptr, list ? list->entries.size() : 0, error, data);
        };
    }

    auto savePlaylistCommand(const LibraryBackend::Shared& library, int64_t id, const std::string& name,
        const std::vector<int64_t>& ids, bool append, std::optional<int32_t> owner = {})
    {
        const auto tracks = std::make_shared<musik::core::TrackList>(library, ids.data(), ids.size());
        if (append) {
            return query::SavePlaylistQuery::Append(library, id, tracks);
        }
        return id ? query::SavePlaylistQuery::Replace(library, id, tracks)
                  : query::SavePlaylistQuery::CreateOwned(library, name, tracks, owner);
    }

    mc_result collectPlaylistId(query::SavePlaylistQuery& command, std::unique_ptr<int64_t>& output) {
        if (command.ResultCode() != MC_OK) {
            return command.ResultCode();
        }
        *output = std::max(int64_t { 0 }, command.GetPlaylistId());
        return MC_OK;
    }

    auto collectDeletedPlaylistId(int64_t id) {
        return [id](query::DeletePlaylistQuery&, std::unique_ptr<int64_t>& output) {
            *output = id;
            return MC_OK;
        };
    }

    auto deliverPlaylistWrite(mc_playlist_write_completion_fn completion) {
        return [completion](mc_result status, int64_t* id, const mc_error* error, void* data) {
            const std::unique_ptr<int64_t> owned(id);
            completion(status, id ? *id : 0, error, data);
        };
    }

    std::shared_ptr<query::TrackListQueryBase> selectionCommand(const LibraryBackend::Shared& library,
        const std::string& category, const std::string& directory, int64_t id, query::TrackSortType order)
    {
        if (category.empty()) {
            return std::make_shared<query::DirectoryTrackListQuery>(library, directory);
        }
        /* the typed query binds extended metadata keys as values. */
        return std::make_shared<query::CategoryTrackListQuery>(library, category, id, "", order);
    }

}

namespace musik { namespace core { namespace ffi { namespace detail {
    mc_result MakeOrderedResult(query::TrackListQueryBase& command, const library::LibraryView::Shared& instance,
        std::unique_ptr<mc_track_result>& output, const std::vector<int64_t>& playlistTrackIds)
    {
        /* keep each result alive while its rows and album headers are copied. */
        const auto rows = command.GetResult();
        const auto headers = command.GetHeaders();
        const auto durations = command.GetDurations();
        if (!rows || !headers || !durations) {
            return MC_ERROR_IO;
        }

        auto result = std::make_shared<TrackResultData>();
        result->library = instance;
        result->ids = rows->GetIds();
        result->playlistTrackIds = playlistTrackIds;
        if (!valid_ids(result->ids.data(), result->ids.size())) {
            return MC_ERROR_IO;
        }
        result->albumStarts.resize(result->ids.size());
        for (const auto row : *headers) {
            if (row >= result->ids.size()) {
                return MC_ERROR_IO;
            }
            result->albumStarts[row] = true;
        }
        for (const auto& album : *durations) {
            if (album.first >= result->ids.size()) {
                return MC_ERROR_IO;
            }
            result->albumDurations.emplace(album.first, album.second);
        }
        output.reset(new mc_track_result { std::move(result) });
        return MC_OK;
    }
} } } }

namespace musik { namespace core { namespace library {
    mc_result OpenPlaylist(const LibraryView& view, mc_context* context, int64_t id,
        mc_track_search_completion_fn completion, void* data, mc_request_id* request)
    {
        const auto instance = view.shared_from_this();
        return ffi::detail::submitManaged<mc_track_result>(
            view, context, "Open playlist", std::make_shared<query::GetPlaylistQuery>(view.NativeBackend(), id),
            [instance](auto& command, auto& output) {
                return ffi::detail::MakeOrderedResult(command, instance, output, command.GetPlaylistTrackIds());
            },
            completion, data, request);
    }

    mc_result OpenSelection(const LibraryView& view, mc_context* context, std::string category, std::string directory,
        int64_t id, query::TrackSortType order, mc_track_search_completion_fn completion, void* data,
        mc_request_id* request)
    {
        const auto instance = view.shared_from_this();
        const auto command = selectionCommand(view.NativeBackend(), category, directory, id, order);
        return ffi::detail::submitManaged<mc_track_result>(
            view, context, category.empty() ? "Open folder" : "Open category", command,
            [instance](auto& query, auto& output) {
                return ffi::detail::MakeOrderedResult(query, instance, output);
            },
            completion, data, request, RequestEffect::Read, instance->GetScopeState());
    }

    mc_result ListAlbums(const LibraryView& view, mc_context* context, std::string filter,
        mc_album_list_completion_fn completion, void* data, mc_request_id* request)
    {
        const auto scopeState = view.GetScopeState();
        return ffi::detail::submitManaged<AlbumEntries>(view, context, "List albums",
            std::make_shared<query::AlbumListQuery>(filter), collectAlbums, deliverEntries<AlbumEntries>(completion),
            data, request, RequestEffect::Read, scopeState);
    }

    mc_result ListSources(const LibraryView& view, mc_context* context, mc_library_sources_completion_fn completion,
        void* data, mc_request_id* request)
    {
        return ffi::detail::submitManaged<SourceEntries>(view, context, "List sources",
            std::make_shared<query::SourceListQuery>(view.NativeBackend()), collectSources,
            deliverEntries<SourceEntries>(completion), data, request);
    }

    mc_result ListPlaylists(const LibraryView& view, mc_context* context, mc_playlist_list_completion_fn completion,
        void* data, mc_request_id* request)
    {
        const auto scopeState = view.GetScopeState();
        return ffi::detail::submitManaged<PlaylistEntries>(view, context, "List playlists", listPlaylistsCommand(),
            collectPlaylists, deliverEntries<PlaylistEntries>(completion), data, request, RequestEffect::Read,
            scopeState);
    }

    mc_result SavePlaylist(const LibraryView& view, mc_context* context, int64_t id, std::string name,
        std::vector<int64_t> ids, bool append, mc_playlist_write_completion_fn completion, void* data,
        mc_request_id* request, std::optional<int32_t> owner)
    {
        return ffi::detail::submitManaged<int64_t>(view, context, append ? "Add tracks to playlist" : "Save playlist",
            savePlaylistCommand(view.NativeBackend(), id, name, ids, append, owner), collectPlaylistId,
            deliverPlaylistWrite(completion), data, request, RequestEffect::Mutation);
    }

    mc_result MovePlaylistRows(const LibraryView& view, mc_context* context, int64_t id, std::vector<size_t> rows,
        size_t destination, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        auto command =
            std::make_shared<query::MovePlaylistRowsQuery>(view.NativeBackend(), id, std::move(rows), destination);
        return ffi::detail::submitManaged<int64_t>(
            view, context, "Move playlist rows", command,
            [](query::MovePlaylistRowsQuery& query, std::unique_ptr<int64_t>& output) -> mc_result {
                if (query.ResultCode() != MC_OK) {
                    return query.ResultCode();
                }
                *output = query.PlaylistId();
                return MC_OK;
            },
            deliverPlaylistWrite(completion), data, request, RequestEffect::Mutation);
    }

    mc_result RemovePlaylistRows(const LibraryView& view, mc_context* context, int64_t id, std::vector<size_t> rows,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        auto command = std::make_shared<query::RemovePlaylistRowsQuery>(view.NativeBackend(), id, std::move(rows));
        return ffi::detail::submitManaged<int64_t>(
            view, context, "Remove playlist rows", command,
            [](query::RemovePlaylistRowsQuery& query, std::unique_ptr<int64_t>& output) -> mc_result {
                if (query.ResultCode() != MC_OK) {
                    return query.ResultCode();
                }
                *output = query.PlaylistId();
                return MC_OK;
            },
            deliverPlaylistWrite(completion), data, request, RequestEffect::Mutation);
    }

    mc_result RenamePlaylist(const LibraryView& view, mc_context* context, int64_t id, std::string name,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        return ffi::detail::submitManaged<int64_t>(view, context, "Rename playlist",
            query::SavePlaylistQuery::Rename(view.NativeBackend(), id, name), collectPlaylistId,
            deliverPlaylistWrite(completion), data, request, RequestEffect::Mutation);
    }

    mc_result DeletePlaylist(const LibraryView& view, mc_context* context, int64_t id,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        return ffi::detail::submitManaged<int64_t>(view, context, "Delete playlist",
            std::make_shared<query::DeletePlaylistQuery>(view.NativeBackend(), id), collectDeletedPlaylistId(id),
            deliverPlaylistWrite(completion), data, request, RequestEffect::Mutation);
    }

    mc_result SetTrackRating(const LibraryView& view, mc_context* context, int64_t id, uint32_t rating,
        mc_library_completion_fn completion, void* data, mc_request_id* request)
    {
        return ffi::detail::submitManaged<bool>(view, context, "Change track rating",
            std::make_shared<query::SetTrackRatingQuery>(id, static_cast<int>(rating)), commandSucceeded,
            deliverStatus(completion), data, request, RequestEffect::Mutation);
    }
} } }
