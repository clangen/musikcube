#include "library-operations.h"
#include "library-operation-submit.h"
#include "managed-query-submit.h"
#include "library-track-reads.h"
#include "../common/primitives.h"
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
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

    using PlaylistEntries = LibraryEntries<mc_playlist_entry>;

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

    mc_result writePlaylist(const library::Library& view, mc_context* context, const mc_library_request& query,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        return SubmitOperation(view.shared_from_this(), context, query,
            [completion, data](mc_result status, library::LibraryBackendResult result, const mc_error* error) {
                const auto* id = std::get_if<int64_t>(&result);
                completion(status, id ? *id : 0, error, data);
            }, request);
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
            if (album.first >= rows.albumStarts.size() || !rows.albumStarts[album.first]) { return MC_ERROR_IO; }
        }
        auto result = std::make_shared<TrackListData>(rows.ids, instance, rows.albumStarts, rows.albumDurations, rows.playlistTrackIds);
        output.reset(new mc_track_list { std::move(result) });
        return MC_OK;
    }
} } } }

namespace musik { namespace core { namespace library {
    mc_result OpenPlaylist(const Library& view, mc_context* context, int64_t id,
        mc_track_search_completion_fn completion, void* data, mc_request_id* request)
    {
        const mc_library_open_playlist query { .id = id, .limit = -1 };
        return SubmitOperation(view.shared_from_this(), context,
            BackendRequest(MC_LIBRARY_OPERATION_OPEN_PLAYLIST, query),
            [completion, data](mc_result status, LibraryBackendResult result, const mc_error* error) {
                auto* tracks = std::get_if<std::unique_ptr<mc_track_list>>(&result);
                completion(status, tracks ? tracks->release() : nullptr, error, data);
            }, request);
    }

    mc_result OpenSelection(const Library& view, mc_context* context, std::string category, std::string directory,
        int64_t id, query::TrackSortType order, mc_track_search_completion_fn completion, void* data,
        mc_request_id* request)
    {
        const auto instance = view.shared_from_this();
        const auto command = selectionCommand(view.Service(), category, directory, id, order);
        return ffi::detail::submitManaged<mc_track_list>(
            view, context, category.empty() ? "Open folder" : "Open category", command,
            [instance](auto& query, auto& output) {
                return ffi::detail::MakeOrderedResult(query, instance, output);
            },
            completion, data, request, RequestEffect::Read, instance->GetScopeState());
    }

    mc_result ListAlbums(const Library& view, mc_context* context, std::string filter,
        mc_album_list_completion_fn completion, void* data, mc_request_id* request)
    {
        const mc_library_album_query query { .name_filter = { filter.data(), filter.size() } };
        return SubmitOperation(view.shared_from_this(), context,
            BackendRequest(MC_LIBRARY_OPERATION_LIST_ALBUMS, query),
            [completion, data](mc_result status, LibraryBackendResult value, const mc_error* error) {
                if (status != MC_OK) {
                    completion(status, nullptr, 0, error, data);
                    return;
                }
                const auto& albums = *static_cast<const mc_library_album_list*>(
                    std::get<std::shared_ptr<void>>(value).get());
                std::vector<mc_album_entry> entries;
                entries.reserve(albums.count);
                for (size_t i = 0; i < albums.count; ++i) {
                    const auto& album = albums.entries[i];
                    entries.push_back({
                        .id = album.id,
                        .title = album.title,
                        .artist = album.artist,
                        .thumbnail_id = album.thumbnail_id,
                    });
                }
                completion(MC_OK, entries.data(), entries.size(), nullptr, data);
            }, request);
    }

    mc_result ListSources(const Library& view, mc_context* context, mc_library_sources_completion_fn completion,
        void* data, mc_request_id* request)
    {
        auto envelope = mc_library_request MC_LIBRARY_REQUEST_DEFAULT;
        envelope.operation = MC_LIBRARY_OPERATION_LIST_SOURCES;
        return SubmitOperation(view.shared_from_this(), context, envelope,
            [completion, data](mc_result status, LibraryBackendResult value, const mc_error* error) {
                const auto* sources = status == MC_OK ? static_cast<const mc_library_source_list*>(
                    std::get<std::shared_ptr<void>>(value).get()) : nullptr;
                completion(status, sources ? sources->entries : nullptr, sources ? sources->count : 0, error, data);
            }, request);
    }

    mc_result ListPlaylists(const Library& view, mc_context* context, mc_playlist_list_completion_fn completion,
        void* data, mc_request_id* request)
    {
        const auto scopeState = view.GetScopeState();
        return ffi::detail::submitManaged<PlaylistEntries>(view, context, "List playlists", listPlaylistsCommand(),
            collectPlaylists, deliverEntries<PlaylistEntries>(completion), data, request, RequestEffect::Read,
            scopeState);
    }

    mc_result SavePlaylist(const Library& view, mc_context* context, int64_t id, std::string name,
        std::vector<int64_t> ids, bool append, mc_playlist_write_completion_fn completion, void* data,
        mc_request_id* request, std::optional<int32_t> owner)
    {
        const mc_library_save_playlist query {
            .id = id,
            .name = { name.data(), name.size() },
            .tracks = ids.data(),
            .count = ids.size(),
            .owner_source = owner ? &*owner : nullptr,
            .append = append,
        };
        return writePlaylist(view, context, BackendRequest(MC_LIBRARY_OPERATION_SAVE_PLAYLIST, query),
            completion, data, request);
    }

    mc_result MovePlaylistRows(const Library& view, mc_context* context, int64_t id, std::vector<size_t> rows,
        size_t destination, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        const mc_library_playlist_rows query {
            .id = id,
            .rows = rows.data(),
            .count = rows.size(),
            .destination = destination,
        };
        return writePlaylist(view, context, BackendRequest(MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS, query),
            completion, data, request);
    }

    mc_result RemovePlaylistRows(const Library& view, mc_context* context, int64_t id, std::vector<size_t> rows,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        const mc_library_playlist_rows query {
            .id = id,
            .rows = rows.data(),
            .count = rows.size(),
        };
        return writePlaylist(view, context, BackendRequest(MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS, query),
            completion, data, request);
    }

    mc_result RenamePlaylist(const Library& view, mc_context* context, int64_t id, std::string name,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        const mc_library_rename_playlist query { .id = id, .name = { name.data(), name.size() } };
        return writePlaylist(view, context, BackendRequest(MC_LIBRARY_OPERATION_RENAME_PLAYLIST, query),
            completion, data, request);
    }

    mc_result DeletePlaylist(const Library& view, mc_context* context, int64_t id,
        mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
    {
        return writePlaylist(view, context, BackendRequest(MC_LIBRARY_OPERATION_DELETE_PLAYLIST, id),
            completion, data, request);
    }

    mc_result SetTrackRating(const Library& view, mc_context* context, int64_t id, uint32_t rating,
        mc_library_completion_fn completion, void* data, mc_request_id* request)
    {
        const mc_library_track_rating query { .id = id, .rating = static_cast<int32_t>(rating) };
        return SubmitOperation(view.shared_from_this(), context,
            BackendRequest(MC_LIBRARY_OPERATION_SET_TRACK_RATING, query),
            [completion, data](mc_result status, LibraryBackendResult, const mc_error* error) {
                completion(status, error, data);
            }, request);
    }
} } }
