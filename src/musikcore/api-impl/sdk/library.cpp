#include <musikcore/library.h>

#include "library-operations.h"
#include "library-operation-submit.h"
#include "async-library-read.h"
#include "../common/subscription-handle.h"

#include "request.h"
#include "../common/error.h"
#include "../common/primitives.h"
#include "../common/library-filter.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace query = musik::core::library::query;

namespace {
    using namespace musik::core::ffi;

    bool copyFields(const mc_string_view* fields, size_t count, size_t maximum, std::vector<std::string>& names) {
        if ((count && !fields) || count > maximum || count > static_cast<size_t>(PTRDIFF_MAX) / sizeof(*fields)) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            if (!valid_text(fields[i], false)) {
                return false;
            }
            names.emplace_back(fields[i].data, fields[i].length);
        }
        if (names.empty()) {
            names.emplace_back(MC_TRACK_FIELD_TITLE);
        }
        return true;
    }


}

mc_result MC_CALL mc_library_create(const mc_library_options* options, mc_library** out_library) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_library || *out_library || !options || options->struct_size < sizeof(options->struct_size)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto kind = read_option(options, &mc_library_options::kind, offsetof(mc_library_options, kind));
        const auto locator = read_option(options, &mc_library_options::locator, offsetof(mc_library_options, locator));
        if (kind != MC_LIBRARY_LOCAL && kind != MC_LIBRARY_REMOTE) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (!valid_text(locator, false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        std::string target(locator.data, locator.length);
        auto instance = std::make_shared<musik::core::library::Library>(std::move(target),
            kind == MC_LIBRARY_LOCAL ? musik::core::LibraryService::Type::Local : musik::core::LibraryService::Type::Remote);
        *out_library = new mc_library { std::move(instance) };
        return MC_OK;
    });
}

void MC_CALL mc_library_destroy(mc_library** library) {
    if (!library) {
        return;
    }
    delete *library;
    *library = nullptr;
}

mc_result MC_CALL mc_context_set_library(mc_context* context, const mc_library* library) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        musik::core::ffi::LibraryStatus status;
        if (library) {
            const auto kind = library->instance->Kind();
            if (kind == musik::core::LibraryService::Type::Provider && !library->instance->IsOpen()) {
                return MC_ERROR_NOT_FOUND;
            }
            status.kind = kind == musik::core::LibraryService::Type::Provider ? MC_LIBRARY_PROVIDER :
                (kind == musik::core::LibraryService::Type::Local ? MC_LIBRARY_LOCAL : MC_LIBRARY_REMOTE);
            status.configured = true;
            if (status.kind == MC_LIBRARY_LOCAL || status.kind == MC_LIBRARY_PROVIDER ||
                library->instance->Matches(library->instance->Service().get()))
            {
                status.state = MC_LIBRARY_CONNECTED;
            }
        }
        return musik::core::ffi::set_context_library(
            *context, library ? library->instance : nullptr, std::move(status));
    });
}

mc_result MC_CALL mc_context_get_library(const mc_context* context, mc_library** out_library) {
    if (!context || !out_library || *out_library) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto instance = musik::core::ffi::context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        *out_library = new mc_library { std::move(instance) };
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_list_albums_async(mc_context* context, const mc_library* library, mc_string_view filter,
    mc_album_list_completion_fn completion, void* user_data, mc_request_id* out_request) {
    if (!out_request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_request = 0;
    if (!context || !completion || !valid_text(filter)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return ListAlbums(*instance, context, std::string(filter.data ? filter.data : "", filter.length), completion,
            user_data, out_request);
    });
}

mc_result MC_CALL mc_library_read_thumbnail_async(mc_context* context, const mc_library* library, int64_t thumbnail_id,
    mc_thumbnail_completion_fn completion, void* user_data, mc_request_id* out_request) {
    if (!out_request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_request = 0;
    if (!context || !completion || thumbnail_id <= 0) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        const auto instance = library ? library->instance : context_library(*context);
        return SubmitOperation(instance, context,
            musik::core::library::BackendRequest(MC_LIBRARY_OPERATION_READ_THUMBNAIL, thumbnail_id),
            [completion, user_data](mc_result status, musik::core::library::LibraryBackendResult result,
                const mc_error* error) {
                mc_byte_view view {};
                if (status == MC_OK) {
                    const auto& bytes = std::get<std::vector<uint8_t>>(result);
                    view = { bytes.data(), bytes.size() };
                }
                completion(status, view, error, user_data);
            }, out_request);
    });
}

mc_result MC_CALL mc_track_set_rating_async(mc_context* context, const mc_track_ref* track, uint32_t rating,
    mc_library_completion_fn completion, void* user_data, mc_request_id* out_request) {
    if (!out_request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_request = 0;
    if (!context || !track || !completion || rating > MC_TRACK_RATING_MAX) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&]() -> mc_result {
        return SetTrackRating(*track->library, context, track->id, rating, completion, user_data, out_request);
    });
}

mc_result MC_CALL mc_library_open_playlist_async(mc_context* context, const mc_library* library, int64_t playlist_id,
    mc_track_search_completion_fn completion, void* user_data, mc_request_id* out_request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !completion || playlist_id <= 0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return OpenPlaylist(*instance, context, playlist_id, completion, user_data, out_request);
    });
}

static mc_result openSelection(mc_context* context, const mc_library* library, mc_string_view category,
    mc_string_view directory, int64_t id, mc_track_search_order order, mc_track_search_completion_fn completion,
    void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !completion || int(order) < 0 || order > MC_TRACK_SEARCH_DURATION) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto input = category.length ? category : directory;
        if (!valid_text(input, false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return OpenSelection(*instance, context, std::string(category.data ? category.data : "", category.length),
            std::string(directory.data ? directory.data : "", directory.length), id,
            static_cast<query::TrackSortType>(order), completion, data, request);
    });
}

mc_result MC_CALL mc_library_open_category_async(mc_context* context, const mc_library* library,
    mc_string_view category, int64_t id, mc_track_search_order order, mc_track_search_completion_fn completion,
    void* data, mc_request_id* request) {
    return openSelection(context, library, category, {}, id, order, completion, data, request);
}

mc_result MC_CALL mc_library_open_directory_async(mc_context* context, const mc_library* library,
    mc_string_view directory, mc_track_search_completion_fn completion, void* data, mc_request_id* request) {
    return openSelection(context, library, {}, directory, 0, MC_TRACK_SEARCH_ALBUM, completion, data, request);
}

mc_result MC_CALL mc_library_make_track_list(
    const mc_library* library, const int64_t* ids, size_t count, mc_track_list** out_result) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_result || *out_result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!library || !valid_ids(ids, count)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::vector<int64_t> trackIds;
        if (count) {
            trackIds.assign(ids, ids + count);
        }
        *out_result = new mc_track_list { std::make_shared<TrackListData>(std::move(trackIds), library->instance) };
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_list_category_fields_async(mc_context* context, const mc_library* library,
    mc_category_fields_completion_fn completion, void* data, mc_request_id* request) {
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    if (!context || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&]() -> mc_result {
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return ListCategoryFields(*instance, context, completion, data, request);
    });
}

mc_result MC_CALL mc_track_ref_get_library(const mc_track_ref* track, mc_library** out_library) {
    if (!track || !out_library || *out_library) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&] {
        *out_library = new mc_library { track->library };
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_filter_categories_by_name_async(mc_context* context, const mc_library* library,
    const mc_category_name_query* query, mc_category_page_completion_fn completion, void* data,
    mc_request_id* request) {
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    if (!context || !query || !completion || query->struct_size < sizeof(*query)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!valid_text(query->field, false) || !valid_text(query->name_filter) ||
            (query->anchor_key && *query->anchor_key < 0) || query->offset > static_cast<size_t>(INT64_MAX) ||
            query->limit > MC_CATEGORY_QUERY_MAX_LIMIT)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (query->name_match_mode > MC_TRACK_SEARCH_REGEX) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return QueryCategories(*instance, context, std::string(query->field.data, query->field.length),
            std::string(query->name_filter.data ? query->name_filter.data : "", query->name_filter.length),
            query->name_match_mode, "", MC_TRACK_SEARCH_SUBSTRING, {}, query->anchor_key ? *query->anchor_key : -1,
            query->offset, query->limit ? query->limit : MC_CATEGORY_QUERY_DEFAULT_LIMIT, completion, data, request);
    });
}

mc_result MC_CALL mc_library_get_related_categories_async(mc_context* context, const mc_library* library,
    const mc_related_categories_query* query, mc_category_page_completion_fn completion, void* data,
    mc_request_id* request) {
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    if (!context || !query || !completion || query->struct_size < offsetof(mc_related_categories_query, name_filter)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        const auto nameFilter = read_option(query, &mc_related_categories_query::name_filter,
            offsetof(mc_related_categories_query, name_filter));
        if (!valid_text(query->field, false) || !valid_text(nameFilter) || (query->anchor_key && *query->anchor_key < 0) ||
            query->offset > static_cast<size_t>(INT64_MAX) || query->limit > MC_CATEGORY_QUERY_MAX_LIMIT)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::string term;
        std::vector<query::CategorySelection> predicates;
        const auto validation = copyLibraryFilter(query->filter, term, predicates);
        if (validation != MC_OK) {
            return validation;
        }
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        const std::string field(query->field.data, query->field.length);
        if (field == MC_LIBRARY_CATEGORY_PLAYLISTS) {
            return MC_ERROR_UNSUPPORTED;
        }
        std::vector<std::pair<std::string, int64_t>> categoryPredicates;
        for (const auto& item : predicates) {
            categoryPredicates.emplace_back(item.field, item.key);
        }
        return QueryCategories(*instance, context, field,
            std::string(nameFilter.data ? nameFilter.data : "", nameFilter.length),
            MC_TRACK_SEARCH_SUBSTRING, std::move(term),
            query->filter.track_match_mode, std::move(categoryPredicates), query->anchor_key ? *query->anchor_key : -1,
            query->offset, query->limit ? query->limit : MC_CATEGORY_QUERY_DEFAULT_LIMIT, completion, data, request);
    });
}

mc_result MC_CALL mc_library_list_playlists_async(mc_context* context, const mc_library* library,
    mc_playlist_list_completion_fn completion, void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !completion) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return ListPlaylists(*instance, context, completion, data, request);
    });
}

mc_result MC_CALL mc_library_save_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    mc_string_view name, const int64_t* ids, size_t count, mc_playlist_write_completion_fn completion, void* data,
    mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !library || !completion || id < 0 || (!id && !name.length) || !valid_text(name) ||
            !valid_ids(ids, count))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library->instance;
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return SavePlaylist(*instance, context, id, std::string(name.data ? name.data : "", name.length),
            count ? std::vector<int64_t>(ids, ids + count) : std::vector<int64_t> {}, false, completion, data, request);
    });
}

mc_result MC_CALL mc_library_append_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    const int64_t* ids, size_t count, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !library || !completion || id <= 0 || !valid_ids(ids, count)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library->instance;
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return SavePlaylist(*instance, context, id, {},
            count ? std::vector<int64_t>(ids, ids + count) : std::vector<int64_t> {}, true, completion, data, request);
    });
}

static mc_result writePlaylistTracks(mc_context* context, const mc_library* library, int64_t id,
    mc_string_view name, const mc_track_list* tracks, bool append, mc_playlist_write_completion_fn completion,
    void* data, mc_request_id* request)
{
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    if (!context || !library || !tracks || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!tracks->data || !tracks->data->library || !tracks->data->library->SameLibrary(*library->instance)) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto& ids = tracks->data->ids;
    return append
        ? mc_library_append_playlist_async(context, library, id, ids.data(), ids.size(), completion, data, request)
        : mc_library_save_playlist_async(context, library, id, name, ids.data(), ids.size(), completion, data, request);
}

mc_result MC_CALL mc_library_save_playlist_from_tracks_async(mc_context* context, const mc_library* library, int64_t id,
    mc_string_view name, const mc_track_list* tracks, mc_playlist_write_completion_fn completion,
    void* data, mc_request_id* request)
{
    return writePlaylistTracks(context, library, id, name, tracks, false, completion, data, request);
}

mc_result MC_CALL mc_library_append_tracks_to_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    const mc_track_list* tracks, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request)
{
    return writePlaylistTracks(context, library, id, {}, tracks, true, completion, data, request);
}

mc_result MC_CALL mc_library_move_playlist_rows_async(mc_context* context, const mc_library* library,
    int64_t playlistId, const size_t* rows, size_t count, size_t destination,
    mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) return MC_ERROR_INVALID_ARGUMENT;
        *request = 0;
        if (!context || !library || !completion || playlistId <= 0 || !rows || !count ||
            count > static_cast<size_t>(PTRDIFF_MAX) / sizeof(*rows)) return MC_ERROR_INVALID_ARGUMENT;
        if (!library->instance) return MC_ERROR_NOT_FOUND;
        return MovePlaylistRows(*library->instance, context, playlistId, std::vector<size_t>(rows, rows + count),
            destination, completion, data, request);
    });
}

mc_result MC_CALL mc_library_remove_playlist_rows_async(mc_context* context, const mc_library* library,
    int64_t playlistId, const size_t* rows, size_t count,
    mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) return MC_ERROR_INVALID_ARGUMENT;
        *request = 0;
        if (!context || !library || !completion || playlistId <= 0 || !rows || !count ||
            count > static_cast<size_t>(PTRDIFF_MAX) / sizeof(*rows)) return MC_ERROR_INVALID_ARGUMENT;
        if (!library->instance) return MC_ERROR_NOT_FOUND;
        return RemovePlaylistRows(*library->instance, context, playlistId, std::vector<size_t>(rows, rows + count),
            completion, data, request);
    });
}

mc_result MC_CALL mc_library_rename_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    mc_string_view name, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !library || !completion || id <= 0 || !valid_text(name, false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library->instance;
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return RenamePlaylist(*instance, context, id, std::string(name.data, name.length), completion, data, request);
    });
}

mc_result MC_CALL mc_library_delete_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !library || !completion || id <= 0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library->instance;
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return DeletePlaylist(*instance, context, id, completion, data, request);
    });
}

mc_result MC_CALL mc_library_query_tracks_async(mc_context* context, const mc_library* library,
    const mc_track_query* query, mc_track_query_completion_fn completion, void* user_data, mc_request_id* out_request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !query || !completion || query->struct_size < sizeof(query->struct_size)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        /* Validate the requested projection before copying inputs for the worker. */
        const auto& limits = context_track_query_limits(*context);
        const auto browse = read_option(query, &mc_track_query::filter, offsetof(mc_track_query, filter));
        const auto count = read_option(query, &mc_track_query::field_count, offsetof(mc_track_query, field_count));
        const auto fields = read_option(query, &mc_track_query::fields, offsetof(mc_track_query, fields));
        std::string term;
        std::vector<query::CategorySelection> selections;
        const auto validation = copyLibraryFilter(browse, term, selections);
        if (validation != MC_OK) {
            return validation;
        }
        const auto flags = read_option(query, &mc_track_query::flags, offsetof(mc_track_query, flags));
        if (flags) {
            return MC_ERROR_UNSUPPORTED;
        }

        const auto offset = read_option(query, &mc_track_query::offset, offsetof(mc_track_query, offset));
        const auto limit = read_option(query, &mc_track_query::limit, offsetof(mc_track_query, limit));
        if (offset > INT64_MAX || limit > limits.max_limit) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto page_limit = limit ? limit : limits.default_limit;

        /* Snapshot inputs before submission. Cancellation leaves worker-owned data alone. */
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        std::vector<std::string> names;
        if (!copyFields(fields, count, limits.max_fields, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::vector<mc_string_view> projected;
        projected.reserve(names.size());
        for (const auto& name : names) {
            projected.push_back({ name.data(), name.size() });
        }
        auto page = mc_track_query MC_TRACK_QUERY_DEFAULT;
        page.filter = browse;
        page.fields = projected.data();
        page.field_count = projected.size();
        page.offset = offset;
        page.limit = page_limit;
        return SubmitOperation(instance, context,
            musik::core::library::BackendRequest(MC_LIBRARY_OPERATION_QUERY_TRACKS, page),
            [completion, user_data](mc_result status, musik::core::library::LibraryBackendResult result,
                const mc_error* error) {
                const auto tracks = std::get_if<std::unique_ptr<mc_track_page>>(&result);
                completion(status, tracks ? tracks->release() : nullptr, error, user_data);
            }, out_request);
    });
}

mc_result MC_CALL mc_library_open_track_search_async(mc_context* context, const mc_library* library,
    const mc_track_search* search, mc_track_search_completion_fn completion, void* user_data,
    mc_request_id* out_request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !search || !completion || search->struct_size < sizeof(search->struct_size)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        auto options = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
        options.options.filter = read_option(search, &mc_track_search::filter, offsetof(mc_track_search, filter));
        options.options.order = read_option(search, &mc_track_search::order, offsetof(mc_track_search, order));
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            query::TrackSearchQuery command("", query::TrackMatchMode::Substring, query::TrackSortType::Album);
            const auto status = copyTrackSearch(options.options.filter, options.options.order, command);
            return status == MC_OK ? MC_ERROR_NOT_FOUND : status;
        }
        return SubmitOperation(instance, context,
            musik::core::library::BackendRequest(MC_LIBRARY_OPERATION_TRACK_SEARCH, options),
            [completion, user_data](mc_result status, musik::core::library::LibraryBackendResult result,
                const mc_error* error) {
                const auto tracks = std::get_if<std::unique_ptr<mc_track_list>>(&result);
                completion(status, tracks ? tracks->release() : nullptr, error, user_data);
            }, out_request);
    });
}

mc_result musik::core::ffi::submit_library_operation(mc_context* context, const mc_library* library,
    const mc_library_request* request, mc_library_query_completion_fn completion,
    void* user_data, mc_request_id* out_request, const void* owner)
{
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !library || !request || request->struct_size != sizeof(*request) || !completion) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (request->version != MC_LIBRARY_QUERY_VERSION_1) {
            return MC_ERROR_UNSUPPORTED;
        }
        return SubmitOperation(library->instance, context, *request,
            [operation = request->operation, completion, user_data](mc_result status,
                musik::core::library::LibraryBackendResult value, const mc_error* error) {
                if (status != MC_OK) {
                    completion(status, nullptr, error, user_data);
                    return;
                }
                auto result = mc_library_query_result MC_LIBRARY_QUERY_RESULT_DEFAULT;
                result.operation = operation;
                mc_byte_view bytes {};
                if (auto* tracks = std::get_if<std::unique_ptr<mc_track_list>>(&value)) {
                    result.payload = tracks->release();
                }
                else if (auto* page = std::get_if<std::unique_ptr<mc_track_page>>(&value)) {
                    result.payload = page->release();
                }
                else if (const auto* image = std::get_if<std::vector<uint8_t>>(&value)) {
                    bytes = { image->data(), image->size() };
                    result.payload = &bytes;
                }
                else if (auto* shared = std::get_if<std::shared_ptr<void>>(&value)) {
                    result.payload = shared->get();
                }
                else if (auto* scalar = std::get_if<int64_t>(&value)) {
                    result.payload = scalar;
                }
                completion(MC_OK, &result, nullptr, user_data);
            }, out_request, {}, owner);
    });
}

mc_result MC_CALL mc_library_submit_operation_async(mc_context* context, const mc_library* library,
    const mc_library_request* request, mc_library_query_completion_fn completion, void* user_data,
    mc_request_id* out_request)
{
    return submit_library_operation(context, library, request, completion, user_data, out_request, nullptr);
}

bool MC_CALL mc_track_list_belongs_to(const mc_track_list* tracks, const mc_library* library) {
    return tracks && tracks->data && tracks->data->library && library && library->instance &&
        tracks->data->library->SameLibrary(*library->instance);
}

bool MC_CALL mc_track_ref_belongs_to(const mc_track_ref* track, const mc_library* library) {
    return track && track->library && library && library->instance &&
        track->library->SameLibrary(*library->instance);
}

size_t MC_CALL mc_track_list_get_count(const mc_track_list* tracks) {
    return tracks ? tracks->data->Size() : 0;
}

int64_t MC_CALL mc_track_list_get_id(const mc_track_list* tracks, size_t trackIndex) {
    return tracks && trackIndex < tracks->data->ids.size() ? tracks->data->ids[trackIndex] : 0;
}

int64_t MC_CALL mc_track_list_get_playlist_track_id(const mc_track_list* tracks, size_t trackIndex) {
    return tracks && tracks->data && trackIndex < tracks->data->playlistTrackIds.size()
        ? tracks->data->playlistTrackIds[trackIndex] : 0;
}

bool MC_CALL mc_track_list_starts_album(const mc_track_list* tracks, size_t trackIndex) {
    return tracks && trackIndex < tracks->data->albumStarts.size() && tracks->data->albumStarts[trackIndex];
}

uint64_t MC_CALL mc_track_list_get_album_duration(const mc_track_list* tracks, size_t trackIndex) {
    if (!tracks) {
        return 0;
    }
    const auto& durations = tracks->data->albumDurations;
    const auto album = durations.find(trackIndex);
    return album == durations.end() ? 0 : album->second;
}

mc_result musik::core::ffi::read_track_list_scoped(mc_context* context, const mc_track_list* tracks,
    const mc_track_range* range, mc_track_query_completion_fn completion, void* user_data, mc_request_id* out_request,
    const void* owner) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !tracks || !range || !completion || range->struct_size < sizeof(range->struct_size)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        static const TrackQueryLimits pluginLimits {
            MC_TRACK_QUERY_DEFAULT_LIMIT,
            MC_TRACK_QUERY_MAX_LIMIT,
            MC_TRACK_QUERY_MAX_FIELDS,
        };
        const auto& limits = owner ? pluginLimits : context_track_query_limits(*context);
        const auto offset = read_option(range, &mc_track_range::offset, offsetof(mc_track_range, offset));
        const auto limit = read_option(range, &mc_track_range::limit, offsetof(mc_track_range, limit));
        const auto count = read_option(range, &mc_track_range::field_count, offsetof(mc_track_range, field_count));
        const auto fields = read_option(range, &mc_track_range::fields, offsetof(mc_track_range, fields));
        std::vector<std::string> names;
        if (limit > limits.max_limit || !copyFields(fields, count, limits.max_fields, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        /* Keep the snapshot alive even when the caller releases its handle. */
        const auto data = tracks->data;
        const auto start = std::min(offset, data->Size());
        const auto size = std::min(limit ? limit : limits.default_limit, data->Size() - start);
        if (data->readDisplayPage) {
            return detail::submitAsyncLibraryRead<mc_track_page>(context, "Read queue metadata",
                [data, start, size, fields = std::move(names)](auto& output, const auto& cancelled) {
                    output = std::make_unique<mc_track_page>();
                    return data->readDisplayPage(start, size, fields, cancelled, *output);
                },
                completion, user_data, out_request, owner);
        }
        return ReadPage(*data->library, context, { data->ids.begin() + start, data->ids.begin() + start + size },
            std::move(names), true, completion, user_data, out_request, owner, data->ids.size());
    });
}

mc_result MC_CALL mc_track_list_read_async(mc_context* context, const mc_track_list* tracks,
    const mc_track_range* range, mc_track_query_completion_fn completion, void* user_data, mc_request_id* out_request) {
    return musik::core::ffi::read_track_list_scoped(
        context, tracks, range, completion, user_data, out_request, nullptr);
}

mc_result MC_CALL mc_track_list_get_cached_track(const mc_track_list* tracks, size_t trackIndex,
    const mc_string_view* fields, size_t field_count, mc_track_page** out_page)
{
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!tracks || !out_page || *out_page) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::vector<std::string> names;
        if (!copyFields(fields, field_count, MC_TRACK_QUERY_MAX_FIELDS, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto& library = tracks->data->library;
        if (!library || trackIndex >= tracks->data->ids.size()) {
            return MC_ERROR_NOT_FOUND;
        }
        auto page = std::make_unique<mc_track_page>();
        if (!library->MetadataCache().Read(tracks->data->ids[trackIndex], names, *page)) {
            return MC_ERROR_NOT_FOUND;
        }
        *out_page = page.release();
        return MC_OK;
    });
}

void MC_CALL mc_track_list_destroy(mc_track_list** tracks) {
    if (!tracks) {
        return;
    }
    delete *tracks;
    *tracks = nullptr;
}

mc_result MC_CALL mc_track_list_get_ref(const mc_track_list* tracks, size_t trackIndex, mc_track_ref** out_track) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_track || *out_track || !tracks) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!tracks->data->library || trackIndex >= tracks->data->ids.size()) {
            return MC_ERROR_NOT_FOUND;
        }
        *out_track = new mc_track_ref { tracks->data->library, tracks->data->ids[trackIndex] };
        return MC_OK;
    });
}

int64_t MC_CALL mc_track_ref_get_id(const mc_track_ref* track) {
    return track ? track->id : 0;
}

void MC_CALL mc_track_ref_destroy(mc_track_ref** track) {
    if (!track) {
        return;
    }
    delete *track;
    *track = nullptr;
}

mc_result MC_CALL mc_track_ref_read_async(mc_context* context, const mc_track_ref* track, const mc_string_view* fields,
    size_t field_count, mc_track_query_completion_fn completion, void* user_data, mc_request_id* out_request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !track || !completion) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::vector<std::string> names;
        if (!copyFields(fields, field_count, context_track_query_limits(*context).max_fields, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        const auto instance = *track;
        return ReadPage(*instance.library, context, { instance.id }, std::move(names), false, completion, user_data,
            out_request, nullptr, 1);
    });
}

size_t MC_CALL mc_track_page_get_count(const mc_track_page* page) {
    return page ? page->rows.size() : 0;
}

size_t MC_CALL mc_track_page_get_total(const mc_track_page* page) {
    return page ? page->total : 0;
}

int64_t MC_CALL mc_track_page_get_id(const mc_track_page* page, size_t trackIndex) {
    return trackIndex < mc_track_page_get_count(page) ? page->rows[trackIndex].id : 0;
}

size_t MC_CALL mc_track_page_get_field_count(const mc_track_page* page) {
    return page ? page->names.size() : 0;
}

mc_string_view MC_CALL mc_track_page_get_field_name(const mc_track_page* page, size_t field) {
    if (field >= mc_track_page_get_field_count(page)) {
        return {};
    }
    const auto& name = page->names[field];
    return { name.c_str(), name.size() };
}

size_t MC_CALL mc_track_page_get_value_count(const mc_track_page* page, size_t trackIndex, size_t field) {
    if (trackIndex >= mc_track_page_get_count(page) || field >= mc_track_page_get_field_count(page)) {
        return 0;
    }
    return page->rows[trackIndex].fields[field].size();
}

mc_string_view MC_CALL mc_track_page_get_string_at(const mc_track_page* page, size_t trackIndex, size_t field, size_t value) {
    if (value >= mc_track_page_get_value_count(page, trackIndex, field)) {
        return {};
    }
    const auto& text = page->rows[trackIndex].fields[field][value];
    return { text.c_str(), text.size() };
}

mc_string_view MC_CALL mc_track_page_get_string(const mc_track_page* page, size_t trackIndex, size_t field) {
    return mc_track_page_get_string_at(page, trackIndex, field, 0);
}

mc_result MC_CALL mc_track_page_get_replay_gain(const mc_track_page* page, size_t trackIndex, mc_replay_gain_values* out_gain) {
    if (!page || !out_gain || out_gain->struct_size < sizeof(*out_gain)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (trackIndex >= page->rows.size() || !page->rows[trackIndex].replayGain) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto size = out_gain->struct_size;
    *out_gain = *page->rows[trackIndex].replayGain;
    out_gain->struct_size = size;
    return MC_OK;
}

void MC_CALL mc_track_page_destroy(mc_track_page** page) {
    if (!page) {
        return;
    }
    delete *page;
    *page = nullptr;
}

mc_result MC_CALL mc_library_list_sources_async(mc_context* context, const mc_library* library,
    mc_library_sources_completion_fn completion, void* data, mc_request_id* request) {
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    if (!context || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        const auto instance = library ? library->instance : context_library(*context);
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return ListSources(*instance, context, completion, data, request);
    });
}

mc_result MC_CALL mc_library_set_scope(mc_library* library, const mc_library_scope* scope) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!library || !scope) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        query::LibraryQueryScope value;
        const auto status = copyLibraryScope(scope, value);
        if (status != MC_OK) {
            return status;
        }
        const auto instance = library->instance;
        instance->GetScopeState()->Replace(std::move(value));
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_clear_scope(mc_library* library) {
    const mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
    return mc_library_set_scope(library, &scope);
}

mc_result MC_CALL mc_library_get_scope(const mc_library* library, mc_library_scope_snapshot** out) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!library || !out || *out) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out = new mc_library_scope_snapshot(library->instance->GetScopeState()->Capture());
        return MC_OK;
    });
}

const mc_library_scope* MC_CALL mc_library_scope_read(const mc_library_scope_snapshot* scope) {
    return scope ? &scope->view : nullptr;
}

void MC_CALL mc_library_scope_destroy(mc_library_scope_snapshot** scope) {
    if (scope) {
        delete *scope;
        *scope = nullptr;
    }
}

mc_result MC_CALL mc_library_subscribe_scope(
    const mc_library* library, mc_event_fn callback, void* data, mc_subscription** out) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!library || !callback || !out || *out) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto view = library->instance;
        auto token = std::make_unique<mc_subscription>();
        token->connection = view->GetScopeState()->SubscribeChanges([origin = view->weak_from_this(), callback, data] {
            if (auto retained = origin.lock()) {
                const mc_library handle { std::move(retained) };
                const mc_library_scope_change event { &handle };
                callback(data, &event);
            }
        });
        *out = token.release();
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_create_playlist_async(mc_context* context, const mc_library* library,
    const mc_playlist_create_options* options, const int64_t* ids, size_t count,
    mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!context || !library || !options || !completion || !valid_ids(ids, count) ||
            options->struct_size < sizeof(options->struct_size))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto name =
            read_option(options, &mc_playlist_create_options::name, offsetof(mc_playlist_create_options, name));
        const auto ownership = read_option(
            options, &mc_playlist_create_options::ownership, offsetof(mc_playlist_create_options, ownership));
        if (!valid_text(name, false) || ownership > MC_PLAYLIST_SOURCE) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::optional<int32_t> owner;
        if (ownership == MC_PLAYLIST_SOURCE) {
            if (options->struct_size < offsetof(mc_playlist_create_options, source_id) + sizeof(options->source_id) ||
                options->source_id < 0)
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            owner = options->source_id;
        }
        return SavePlaylist(*library->instance, context, 0, std::string(name.data, name.length),
            count ? std::vector<int64_t>(ids, ids + count) : std::vector<int64_t> {}, false, completion, data, request,
            owner);
    });
}
