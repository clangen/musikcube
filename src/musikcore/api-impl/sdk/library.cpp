#include <musikcore/library.h>

#include "library-operations.h"
#include "async-library-read.h"
#include "scoped-library-request.h"
#include "../common/subscription-handle.h"

#include "library-track-reads.h"
#include "../common/error.h"
#include "../common/primitives.h"
#include "../common/library-filter.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <utf8.h>
#include <utility>
#include <vector>

namespace query = musik::core::library::query;

bool TrackListData::IsMixedLibrary() const {
    const auto libraries = this->Libraries();
    if (libraries.empty()) {
        return false;
    }
    const auto& first = libraries.front();
    return !first || std::any_of(libraries.begin() + 1, libraries.end(), [&](const auto& library) {
        return !library || !first->SameLibrary(*library);
    });
}

bool TrackListData::BelongsTo(const musik::core::library::Library& library) const {
    return !this->libraries.empty() && !this->IsMixedLibrary() && this->libraries.front()->SameLibrary(library);
}

std::shared_ptr<const TrackListData> TrackListData::CopyRows(std::span<const size_t> indices) const {
    /* copy each id with its handle in the order requested, including repeats.
    an invalid index or missing handle fails the entire copy. */
    std::vector<int64_t> ids;
    std::vector<LibraryPtr> libraries;
    ids.reserve(indices.size());
    libraries.reserve(indices.size());
    for (const auto index : indices) {
        auto library = this->LibraryAt(index);
        if (!library) {
            return {};
        }
        ids.push_back(this->ids[index]);
        libraries.push_back(std::move(library));
    }
    return std::make_shared<TrackListData>(std::move(ids), std::move(libraries));
}

struct musik::core::ffi::LibraryRequestContext::LibraryChangeSubscription {
    struct Cancel {
        std::weak_ptr<runtime::Dispatcher> mainDispatcher;
        mc_request_id id;

        void operator()() const {
            if (auto service = this->mainDispatcher.lock()) {
                service->Cancel(this->id);
            }
        }
    };

    explicit LibraryChangeSubscription(std::stop_token changed) : changed(std::move(changed)) {}
    std::stop_token changed;
    std::optional<std::stop_callback<Cancel>> cancel;
};

musik::core::ffi::LibraryRequestContext::LibraryRequestContext(mc_context* context, const mc_library* handle)
: context(context) {
    if (handle) {
        this->library = handle->instance;
    }
    else {
        std::lock_guard lock(context->mutex);
        this->library = context->libraryState.library;
        this->libraryChangeSubscription =
            std::make_shared<LibraryChangeSubscription>(context->libraryState.selectionChangedStop.get_token());
    }
}

musik::core::ffi::LibraryRequestContext musik::core::ffi::LibraryRequestContext::WithSourceFilter() const {
    auto filtered = *this;
    filtered.sourceFilter = ScopedLibraryRequest::Create(this->context, this->library->GetScopeState());
    return filtered;
}

mc_result musik::core::ffi::LibraryRequestContext::Read(runtime::Dispatcher& worker, runtime::Dispatcher::Work read,
    runtime::Dispatcher::Completion completion, mc_request_id* id) const
{
    if (!this->library->BelongsTo(*this->context->mainDispatcher)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto status = context->mainDispatcher->Read(worker, std::move(read), ReadCompletion(std::move(completion)), id, plugin);
    if (status == MC_OK) CancelOnLibraryChange(*id);
    return status;
}

mc_result musik::core::ffi::LibraryRequestContext::Read(runtime::Dispatcher::Start start,
    runtime::Dispatcher::Completion completion, mc_request_id* id) const
{
    if (!this->library->BelongsTo(*this->context->mainDispatcher)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto status = context->mainDispatcher->Read(std::move(start), ReadCompletion(std::move(completion)), id, plugin);
    if (status == MC_OK) CancelOnLibraryChange(*id);
    return status;
}

musik::core::runtime::Dispatcher::Completion musik::core::ffi::LibraryRequestContext::ReadCompletion(
    runtime::Dispatcher::Completion completion) const
{
    if (!libraryChangeSubscription && !sourceFilter) return completion;
    /* Keep the cancellation registration until delivery. A library switch can
       happen after the worker finishes but before the host runs its callback. */
    return [requestContext = *this, completion = std::move(completion)](mc_result status) {
        completion(requestContext.IsCurrent() ? status : MC_ERROR_CANCELLED);
    };
}

void musik::core::ffi::LibraryRequestContext::CancelOnLibraryChange(mc_request_id id) const {
    if (this->libraryChangeSubscription) {
        /* If the selection changed during submission, registration cancels immediately. */
        const LibraryChangeSubscription::Cancel cancel{this->context->mainDispatcher, id};
        this->libraryChangeSubscription->cancel.emplace(this->libraryChangeSubscription->changed, cancel);
    }
    if (this->sourceFilter) {
        this->sourceFilter->Bind(id);
    }
}

bool musik::core::ffi::LibraryRequestContext::IsCurrent() const {
    if (this->sourceFilter && !this->sourceFilter->IsCurrent()) {
        return false;
    }
    if (!this->libraryChangeSubscription) {
        return true;
    }
    /* two handles to the same library can have different source filters. */
    return !this->libraryChangeSubscription->changed.stop_requested() && this->library == context_library(*this->context);
}


namespace {
    using namespace musik::core::ffi;

    bool copyFields(const char* const* fields, size_t count, size_t maximum, std::vector<std::string>& names) {
        if ((count && !fields) || count > maximum || count > static_cast<size_t>(PTRDIFF_MAX) / sizeof(*fields)) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            if (!valid_text(fields[i], false)) {
                return false;
            }
            names.emplace_back(fields[i]);
        }
        if (names.empty()) {
            names.emplace_back(MC_TRACK_FIELD_TITLE);
        }
        return true;
    }

    bool validLibraryDirectory(const char* directory, mc_library** out) {
        return out && !*out && directory && *directory && utf8::is_valid(directory, directory + std::strlen(directory));
    }
}

mc_result MC_CALL mc_library_open_local(
    mc_context* context, const char* directory, mc_library_access access, mc_library** out_library)
{
    if (!context || !validLibraryDirectory(directory, out_library) ||
        (access != MC_LIBRARY_READ_ONLY && access != MC_LIBRARY_READ_WRITE &&
            access != MC_LIBRARY_READ_WRITE_EXISTING))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (context->mainDispatcher->IsStopping()) {
            return MC_ERROR_BUSY;
        }
        if (access != MC_LIBRARY_READ_ONLY) {
            auto open = [&] { return musik::core::ffi::OpenWritableLibrary(*context, directory, access, out_library); };
            return context->services == MC_SERVICE_NONE ? open() : context->mainDispatcher->Call(open);
        }
        auto instance = std::make_shared<musik::core::library::Library>(directory, context->mainDispatcher);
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

namespace {
    musik::core::ffi::LibraryStatus libraryStatus(const musik::core::library::Library::Shared& library) {
        using namespace musik::core;
        ffi::LibraryStatus status;
        if (library->Kind() == LibraryService::Type::Local) {
            status.kind = MC_LIBRARY_LOCAL;
            status.state = library->IsLocalOpen() ? MC_LIBRARY_CONNECTED : MC_LIBRARY_DISCONNECTED;
        }
        else {
            status.kind = MC_LIBRARY_REMOTE;
            const auto& service = library->Service();
            if (library->Matches(service.get())) {
                auto connected = ffi::CaptureLibraryStatus(service);
                /* the session can reconnect while copying its endpoint. */
                if (library->Matches(service.get())) {
                    status = std::move(connected);
                }
            }
        }
        return status;
    }

    void readStatus(const musik::core::ffi::LibraryStatus& status,
        const musik::core::library::Library::Shared& library, mc_library_status_fn read, void* data)
    {
        const mc_library_status snapshot {
            .kind = status.kind,
            .state = status.state,
            .error = status.error,
            .configured = status.kind == MC_LIBRARY_REMOTE ||
                (library && library->Service() && library->Service()->IsConfigured()),
            .endpoint = status.endpoint.c_str(),
            .server_version = status.serverVersion.c_str(),
            .capabilities = library ? library->Capabilities() : 0u,
            .uuid = library ? library->Uuid().c_str() : "",
        };
        read(data, &snapshot);
    }
}

mc_result MC_CALL mc_context_read_library_status(const mc_context* context, mc_library_status_fn read, void* userData) {
    if (!context || !read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        musik::core::ffi::LibraryStatus status;
        musik::core::library::Library::Shared library;
        {
            std::lock_guard lock(context->mutex);
            library = context->libraryState.library;
            status = context->libraryState.status;
        }
        /* only a running managed context observes remote connection changes. */
        const bool observing = (context->services & MC_SERVICE_LIBRARY) && !context->mainDispatcher->IsStopping();
        if (library && !observing) {
            status = libraryStatus(library);
        }
        readStatus(status, library, read, userData);
        return MC_OK;
    });
}

mc_result MC_CALL mc_library_read_status(const mc_library* library, mc_library_status_fn read, void* data) {
    if (!library || !read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    using namespace musik::core;
    return ffi::exception_barrier(nullptr, [&] {
        const auto status = libraryStatus(library->instance);
        readStatus(status, library->instance, read, data);
        return MC_OK;
    });
}

bool MC_CALL mc_library_is_same(const mc_library* first, const mc_library* second) {
    return first && second && first->instance->SameLibrary(*second->instance);
}

mc_result MC_CALL mc_context_set_library(mc_context* context, const mc_library* library) {
    if (!context || (library && !library->instance->BelongsTo(*context->mainDispatcher))) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        musik::core::ffi::LibraryStatus status;
        if (library) {
            status.kind = library->instance->Kind() == musik::core::LibraryService::Type::Local
                ? MC_LIBRARY_LOCAL : MC_LIBRARY_REMOTE;
        }
        return musik::core::ffi::set_context_library(
            *context, library ? library->instance : nullptr, std::move(status));
    });
}

mc_result MC_CALL mc_context_get_default_local_library(const mc_context* context, mc_library** out_library) {
    if (!context || !out_library || *out_library) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!context->defaultLocalLibrary) {
        return MC_ERROR_UNSUPPORTED;
    }
    if (context->mainDispatcher->IsStopping()) {
        return MC_ERROR_BUSY;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        *out_library = new mc_library { context->defaultLocalLibrary };
        return MC_OK;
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

mc_result MC_CALL mc_library_list_albums_async(mc_context* context, const mc_library* library, const char* filter,
    mc_album_list_completion_fn completion, void* user_data, mc_request_id* out_request) {
    if (!out_request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_request = 0;
    if (!context || !completion || !valid_text(filter)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::ListAlbums(requestContext, std::string(filter ? filter : ""), completion,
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::ReadThumbnailAsync(requestContext, thumbnail_id, completion, user_data, out_request);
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
        return musik::core::library::SetTrackRating({ context, track->library }, track->id, rating, completion, user_data, out_request);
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::OpenPlaylist(requestContext, playlist_id, completion, user_data, out_request);
    });
}

static mc_result openSelection(mc_context* context, const mc_library* library, const char* category,
    const char* directory, int64_t id, mc_track_search_order order, mc_track_search_completion_fn completion,
    void* data, mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !completion || int(order) < 0 || order > MC_TRACK_SEARCH_DURATION) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto input = category && *category ? category : directory;
        if (!valid_text(input, false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::OpenSelection(requestContext, std::string(category ? category : ""),
            std::string(directory ? directory : ""), id,
            static_cast<query::TrackSortType>(order), completion, data, request);
    });
}

mc_result MC_CALL mc_library_open_category_async(mc_context* context, const mc_library* library,
    const char* category, int64_t id, mc_track_search_order order, mc_track_search_completion_fn completion,
    void* data, mc_request_id* request) {
    return openSelection(context, library, category, {}, id, order, completion, data, request);
}

mc_result MC_CALL mc_library_open_directory_async(mc_context* context, const mc_library* library,
    const char* directory, mc_track_search_completion_fn completion, void* data, mc_request_id* request) {
    return openSelection(context, library, {}, directory, 0, MC_TRACK_SEARCH_ALBUM, completion, data, request);
}

mc_result MC_CALL mc_library_make_track_list(
    const mc_library* library, const int64_t* ids, size_t count, mc_track_list** out_result) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_result || *out_result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!library || !mc_track_list::ValidCount(count) || !valid_ids(ids, count)) {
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::ListCategoryFields(requestContext, completion, data, request);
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
        if (!valid_text(query->field, false) ||
            (query->anchor_key && *query->anchor_key < 0) || query->offset > static_cast<size_t>(INT64_MAX) ||
            query->limit > MC_CATEGORY_QUERY_MAX_LIMIT)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (query->name_match_mode > MC_TRACK_SEARCH_REGEX) {
            return MC_ERROR_UNSUPPORTED;
        }
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::QueryCategories(requestContext, std::string(query->field),
            query->name_filter ? query->name_filter : "",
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
        if (!valid_text(query->field, false) || (query->anchor_key && *query->anchor_key < 0) ||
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        const std::string field(query->field);
        if (field == MC_LIBRARY_CATEGORY_PLAYLISTS) {
            return MC_ERROR_UNSUPPORTED;
        }
        std::vector<std::pair<std::string, int64_t>> categoryPredicates;
        for (const auto& item : predicates) {
            categoryPredicates.emplace_back(item.field, item.key);
        }
        return musik::core::library::QueryCategories(requestContext, field,
            nameFilter ? nameFilter : "",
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::ListPlaylists(requestContext, completion, data, request);
    });
}

mc_result MC_CALL mc_library_save_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    const char* name, const int64_t* ids, size_t count, mc_playlist_write_completion_fn completion, void* data,
    mc_request_id* request) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *request = 0;
        if (!context || !library || !completion || id < 0 || (!id && (!name || !*name)) || !valid_text(name) ||
            !valid_ids(ids, count))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto instance = library->instance;
        if (!instance) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::SavePlaylist({ context, instance }, id, std::string(name ? name : ""),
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
        return musik::core::library::SavePlaylist({ context, instance }, id, {},
            count ? std::vector<int64_t>(ids, ids + count) : std::vector<int64_t> {}, true, completion, data, request);
    });
}

static mc_result writePlaylistTracks(mc_context* context, const mc_library* library, int64_t id,
    const char* name, const mc_track_list* tracks, bool append, mc_playlist_write_completion_fn completion,
    void* data, mc_request_id* request)
{
    if (!request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *request = 0;
    if (!context || !library || !tracks || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!tracks->data || !tracks->data->BelongsTo(*library->instance)) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto& ids = tracks->data->ids;
    return append
        ? mc_library_append_playlist_async(context, library, id, ids.data(), ids.size(), completion, data, request)
        : mc_library_save_playlist_async(context, library, id, name, ids.data(), ids.size(), completion, data, request);
}

mc_result MC_CALL mc_library_save_playlist_from_tracks_async(mc_context* context, const mc_library* library, int64_t id,
    const char* name, const mc_track_list* tracks, mc_playlist_write_completion_fn completion,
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
        return musik::core::library::MovePlaylistRows({ context, library->instance }, playlistId, std::vector<size_t>(rows, rows + count),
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
        return musik::core::library::RemovePlaylistRows({ context, library->instance }, playlistId, std::vector<size_t>(rows, rows + count),
            completion, data, request);
    });
}

mc_result MC_CALL mc_library_rename_playlist_async(mc_context* context, const mc_library* library, int64_t id,
    const char* name, mc_playlist_write_completion_fn completion, void* data, mc_request_id* request) {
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
        return musik::core::library::RenamePlaylist({ context, instance }, id, std::string(name), completion, data, request);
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
        return musik::core::library::DeletePlaylist({ context, instance }, id, completion, data, request);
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
        const auto& limits = context->track_query_limits;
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        std::vector<std::string> names;
        if (!copyFields(fields, count, limits.max_fields, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        query::TrackPageQuery page(term, names, offset, page_limit);
        page.includeTotal = true;
        page.matchMode = browse.track_match_mode == MC_TRACK_SEARCH_REGEX ? query::TrackMatchMode::Regex
                                                                          : query::TrackMatchMode::Substring;
        page.selections = std::move(selections);
        return musik::core::library::QueryTracks(requestContext, page, completion, user_data, out_request);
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

        const auto browse = read_option(search, &mc_track_search::filter, offsetof(mc_track_search, filter));
        const auto order = read_option(search, &mc_track_search::order, offsetof(mc_track_search, order));
        query::TrackSearchQuery command("", query::TrackMatchMode::Substring, query::TrackSortType::Album);
        const auto validation = copyTrackSearch(browse, order, command);
        if (validation != MC_OK) {
            return validation;
        }
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::Search(requestContext, command, completion, user_data, out_request);
    });
}

size_t MC_CALL mc_track_list_get_count(const mc_track_list* tracks) {
    return tracks ? tracks->data->Size() : 0;
}

int64_t MC_CALL mc_track_list_get_id(const mc_track_list* tracks, size_t trackIndex) {
    return tracks && trackIndex < tracks->data->ids.size() ? tracks->data->ids[trackIndex] : 0;
}

mc_result MC_CALL mc_track_list_copy_rows(
    const mc_track_list* source, const size_t* indices, size_t count, mc_track_list** out_tracks)
{
    if (!source || !indices || !count || !out_tracks || *out_tracks || !mc_track_list::ValidCount(count)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        auto result = source->data->CopyRows({ indices, count });
        if (!result) {
            return MC_ERROR_NOT_FOUND;
        }
        *out_tracks = new mc_track_list { std::move(result) };
        return MC_OK;
    });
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
    const mc_track_range* range, mc_track_query_completion_fn callback, void* user_data, mc_request_id* out_request,
    std::stop_token owner) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_request) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *out_request = 0;
        if (!context || !tracks || !range || !callback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        static constexpr mc_context::TrackQueryLimits pluginLimits {
            .default_limit = MC_TRACK_QUERY_DEFAULT_LIMIT,
            .max_limit = MC_TRACK_QUERY_MAX_LIMIT,
            .max_fields = MC_TRACK_QUERY_MAX_FIELDS,
        };
        const auto& limits = owner.stop_possible() ? pluginLimits : context->track_query_limits;
        const auto offset = range->offset;
        const auto limit = range->limit;
        const auto count = range->field_count;
        const auto fields = range->fields;
        std::vector<std::string> names;
        if (limit > limits.max_limit || !copyFields(fields, count, limits.max_fields, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        /* Keep the snapshot alive even when the caller releases its handle. */
        const auto data = tracks->data;
        const auto start = std::min(offset, data->Size());
        const auto size = std::min(limit ? limit : limits.default_limit, data->Size() - start);
        return musik::core::library::ReadPage(
            context, data, start, size, std::move(names), callback, user_data, out_request, owner);
    });
}

mc_result MC_CALL mc_track_list_read_async(mc_context* context, const mc_track_list* tracks,
    const mc_track_range* range, mc_track_query_completion_fn completion, void* user_data, mc_request_id* out_request) {
    return musik::core::ffi::read_track_list_scoped(
        context, tracks, range, completion, user_data, out_request, {});
}

mc_result MC_CALL mc_track_list_get_cached_track(const mc_track_list* tracks, size_t trackIndex,
    const char* const* fields, size_t field_count, mc_track_page** out_page)
{
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!tracks || !out_page || *out_page) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::vector<std::string> names;
        if (!copyFields(fields, field_count, MC_TRACK_QUERY_MAX_FIELDS, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto library = tracks->data->LibraryAt(trackIndex);
        if (!library) {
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
        auto library = tracks->data->LibraryAt(trackIndex);
        if (!library) {
            return MC_ERROR_NOT_FOUND;
        }
        *out_track = new mc_track_ref { std::move(library), tracks->data->ids[trackIndex] };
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

mc_result MC_CALL mc_track_ref_read_async(mc_context* context, const mc_track_ref* track, const char* const* fields,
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
        if (!copyFields(fields, field_count, context->track_query_limits.max_fields, names)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        const auto instance = *track;
        return musik::core::library::ReadPage({ context, instance.library }, { instance.id }, std::move(names), false, completion, user_data,
            out_request, 1);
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
    if (!page || !out_gain) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (trackIndex >= page->rows.size() || !page->rows[trackIndex].replayGain) {
        return MC_ERROR_NOT_FOUND;
    }
    *out_gain = *page->rows[trackIndex].replayGain;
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
        const LibraryRequestContext requestContext(context, library);
        if (!requestContext.library) {
            return MC_ERROR_NOT_FOUND;
        }
        return musik::core::library::ListSources(requestContext, completion, data, request);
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

const mc_library_scope* MC_CALL mc_library_scope_read(const mc_library_scope_snapshot* snapshot) {
    return snapshot ? &snapshot->scope : nullptr;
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
        const auto selectedLibrary = library->instance;
        return make_subscription(out, [&] {
            return selectedLibrary->GetScopeState()->SubscribeChanges([weakLibrary = selectedLibrary->weak_from_this(), callback, data] {
                if (auto retained = weakLibrary.lock()) {
                    const mc_library handle { std::move(retained) };
                    const mc_library_scope_change event { &handle };
                    callback(data, &event);
                }
            });
        });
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
        if (!context || !library || !options || !completion || !valid_ids(ids, count)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto name = options->name;
        const auto ownership = options->ownership;
        if (!valid_text(name, false) || ownership > MC_PLAYLIST_SOURCE) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::optional<int32_t> owner;
        if (ownership == MC_PLAYLIST_SOURCE) {
            if (options->source_id < 0) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            owner = options->source_id;
        }
        return musik::core::library::SavePlaylist({ context, library->instance }, 0, std::string(name),
            count ? std::vector<int64_t>(ids, ids + count) : std::vector<int64_t> {}, false, completion, data, request,
            owner);
    });
}
