//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"
#include "PluginLibraryService.h"

#include <musikcore/debug.h>
#include <musikcore/common/Contract.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/common/primitives.h>
#include <musikcore/api-impl/common/library-filter.h>
#include <musikcore/api-impl/sdk/library-operations.h>
#include <musikcore/api-impl/sdk/context-internal.h>
#include <musikcore/db/ScopedTransaction.h>
#include <musikcore/library/query/AlbumListQuery.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/AppendPlaylistQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DeletePlaylistQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>
#include <musikcore/library/query/LyricsQuery.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/SavePlaylistQuery.h>
#include <musikcore/library/query/TrackListQueryBase.h>
#include "../sdk/library-track-reads.h"
#include <musikcore/library/query/PlaylistTrackQueries.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/QueryRegistry.h>
#include <nlohmann/json.hpp>
#include <musikcore/message.hpp>
#include <musikcore/support/Messages.h>
#include <musikcore/support/Common.h>
#include <vector>
#include <map>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>
#include <unordered_set>
#include <chrono>

#define TAG "PluginLibraryService"

using namespace musik::core;
using musik::core::plugin::PluginLibraryService;
using namespace musik::core::db;
using namespace musik::core::library::query;
using namespace musik::core::library;
using namespace musik::core::runtime;

using PredicateList = musik::core::library::query::category::PredicateList;

/* DATA PROVIDER */

PluginLibraryService::PluginLibraryService(mc_context& context, musik::core::LibraryService::Shared library,
    musik::core::ffi::PluginRegistry::Capability<mc_playback_remote_factory> factory)
: context(context)
, instance(musik::core::ffi::CreateLibrary(library))
, factory(std::move(factory))
, api {
    .struct_size = sizeof(mc_plugin_library_service),
    .context = this,
    .search_tracks = SearchTracks,
    .tracks_by_external_ids = TracksByExternalIds,
    .tracks_by_ids = TracksByIds,
    .tracks_by_category = TracksByCategory,
    .tracks_by_categories = TracksByCategories,
    .read_tracks = ReadTracks,
    .read_tracks_async = ReadTracksAsync,
    .run_query = RunQuery,
    .list_category_fields = ListCategoryFields,
    .list_categories = ListCategoriesHost,
    .list_filtered_categories = ListFilteredCategories,
    .list_albums = ListAlbumsHost,
    .read_thumbnail = ReadThumbnail,
    .save_playlist = SavePlaylistHost,
    .rename_playlist = RenamePlaylistHost,
    .append_playlist = AppendPlaylistHost,
    .remove_playlist_entries = RemovePlaylistEntries,
    .delete_playlist = DeletePlaylistHost,
    .read_library_thumbnail = ReadLibraryThumbnail,
    .get_track_id = GetTrackId,
    .get_track_ids = GetTrackIds,
    .library_uuid = this->instance->Uuid().c_str(),
} {}

PluginLibraryService::~PluginLibraryService() {
    this->CancelReads();
}

int64_t MC_CALL PluginLibraryService::GetTrackId(void* context, const mc_track_ref* track) {
    const auto* self = static_cast<PluginLibraryService*>(context);
    return self && track && track->library && track->library->SameLibrary(*self->instance)
        ? track->id
        : 0;
}

mc_result MC_CALL PluginLibraryService::GetTrackIds(void* context, const mc_track_list* tracks,
    const int64_t** ids, size_t* count)
{
    if (!ids || !count) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *ids = nullptr;
    *count = 0;
    if (!context || !tracks || !tracks->data) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto& self = *static_cast<PluginLibraryService*>(context);
    if (!tracks->data->library || !tracks->data->library->SameLibrary(*self.instance)) {
        return MC_ERROR_NOT_FOUND;
    }
    *ids = tracks->data->ids.data();
    *count = tracks->data->ids.size();
    return MC_OK;
}

mc_result PluginLibraryService::WatchPlaylists(
    mc_playlist_changed_fn callback, void* data, mc_subscription** out) const
{
    /* keep serving local edits even when the application selects a remote tab. */
    const mc_library local {
        .instance = this->instance,
    };
    return mc_playlist_register_listener(&this->context, &local, callback, data, out);
}

void PluginLibraryService::CancelReads() noexcept {
    this->context.mainDispatcher->CancelOwned(this->cancelled);
}

namespace {
    /* the result owns its library instance, so it remains usable after the
    plugin releases the host service. */
    mc_result trackList(const std::shared_ptr<const musik::core::library::Library>& instance,
        const std::shared_ptr<TrackListQueryBase>& query, mc_track_list** out) {
        std::unique_ptr<mc_track_list> result;
        const auto status = musik::core::ffi::detail::MakeOrderedResult(*query, instance, result);
        *out = result.release();
        return status;
    }

    mc_result runScopedQuery(const Library& library, const mc_library_scope* scope,
        const std::shared_ptr<QueryBase>& query)
    {
        LibraryQueryScope selection;
        const auto status = musik::core::ffi::copyLibraryScope(scope, selection);
        if (status != MC_OK) {
            return status;
        }
        query->SetScope(std::move(selection));
        return library.Service()->EnqueueAndWait(query) && query->GetStatus() == IQuery::Finished
            ? MC_OK
            : MC_ERROR_IO;
    }

    void deliverCategories(const CategoryValues& values, mc_category_list_completion_fn completion, void* userData) {
        std::vector<mc_category_entry> entries;
        entries.reserve(values.size());
        for (const auto& row : values) {
            entries.push_back({
                .key = row.id,
                .value = {
                    .data = row.value.data(),
                    .length = row.value.size(),
                },
            });
        }
        try {
            completion(MC_OK, entries.data(), entries.size(), nullptr, userData);
        }
        catch (...) {
            musik::contract::Assert(false, "library plugin callback threw");
        }
    }

    bool validSelections(const mc_library_category_selection* selections, size_t count) {
        if ((count && !selections) || count > PTRDIFF_MAX / sizeof(*selections)) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            if (!musik::core::ffi::valid_text(selections[i].field, false)) {
                return false;
            }
        }
        return true;
    }

    PredicateList copySelections(const mc_library_category_selection* selections, size_t count) {
        PredicateList result;
        for (size_t i = 0; i < count; ++i) {
            result.emplace_back(std::string(selections[i].field.data, selections[i].field.length), selections[i].id);
        }
        return result;
    }
}

mc_result MC_CALL PluginLibraryService::SearchTracks(
    void* context, const mc_library_scope* scope, const mc_track_search* search, int32_t limit, int32_t offset, mc_track_list** result) {
    if (!context || !search || search->struct_size < sizeof(*search) || !result || *result ||
        limit < -1 || offset < 0)
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        TrackSearchQuery request("", TrackMatchMode::Substring, TrackSortType::Album, limit, offset);
        const auto status = musik::core::ffi::copyTrackSearch(search->filter, search->order, request);
        if (status != MC_OK) {
            return status == MC_ERROR_UNSUPPORTED ? MC_ERROR_INVALID_ARGUMENT : status;
        }
        const auto query = MakeTrackSearchQuery(request);
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }
        return trackList(self.instance, query, result);
    });
}

mc_result MC_CALL PluginLibraryService::TracksByIds(
    void* context, const mc_library_scope* scope, const int64_t* ids, size_t count, mc_track_list** result) {
    if (!context || !result || *result || !musik::core::ffi::valid_ids(ids, count)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        LibraryQueryScope selection;
        if (const auto status = musik::core::ffi::copyLibraryScope(scope, selection); status != MC_OK) {
            return status;
        }
        std::vector<int64_t> trackIds;
        if (count) {
            trackIds.assign(ids, ids + count);
        }
        *result = new mc_track_list { std::make_shared<TrackListData>(std::move(trackIds), self.instance, std::vector<bool>(count)) };
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::TracksByExternalIds(
    void* context, const mc_library_scope* scope, const mc_string_view* ids, size_t count, mc_track_list** result) {
    if (!context || !result || *result || (count && !ids) || count > PTRDIFF_MAX / sizeof(*ids)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!musik::core::ffi::valid_text(ids[i], false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!count) {
        return TracksByIds(context, scope, nullptr, 0, result);
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        std::vector<std::string> storage;
        std::vector<const char*> values;
        storage.reserve(count);
        values.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            storage.emplace_back(ids[i].data, ids[i].length);
        }
        for (const auto& value : storage) {
            values.push_back(value.c_str());
        }
        auto query =
            std::make_shared<ExternalIdListToTrackListQuery>(values.data(), count);
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }
        return trackList(self.instance, query, result);
    });
}

mc_result MC_CALL PluginLibraryService::TracksByCategory(void* context, const mc_library_scope* scope, mc_string_view field, int64_t id,
    mc_string_view filter, int32_t limit, int32_t offset, mc_track_list** result) {
    if (!context || !result || *result || !musik::core::ffi::valid_text(field) ||
        !musik::core::ffi::valid_text(filter) || id < 0 || limit < -1 || offset < 0)
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        const std::string category(field.data ? field.data : "", field.length);
        const std::string term(filter.data ? filter.data : "", filter.length);
        std::shared_ptr<TrackListQueryBase> query;
        if (category == MC_LIBRARY_CATEGORY_PLAYLISTS && id > 0) {
            query = std::make_shared<GetPlaylistQuery>(id);
        }
        else if (!category.empty() && id > 0) {
            query = std::make_shared<CategoryTrackListQuery>(category, id, term);
        }
        else {
            query = std::make_shared<CategoryTrackListQuery>(term);
        }
        if (limit >= 0) {
            query->SetLimitAndOffset(limit, offset);
        }
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }
        return trackList(self.instance, query, result);
    });
}

mc_result MC_CALL PluginLibraryService::TracksByCategories(void* context, const mc_library_scope* scope,
    const mc_library_category_selection* selections, size_t selectionCount, mc_string_view filter,
    mc_track_search_order order, int32_t limit, int32_t offset, mc_track_list** result) {
    if (!context || !result || *result || !validSelections(selections, selectionCount) ||
        !musik::core::ffi::valid_text(filter) || order > MC_TRACK_SEARCH_DURATION || limit < -1 || offset < 0)
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        auto query = std::make_shared<CategoryTrackListQuery>(copySelections(selections, selectionCount), std::string(filter.data ? filter.data : "", filter.length),
            static_cast<TrackSortType>(order));
        if (limit >= 0) {
            query->SetLimitAndOffset(limit, offset);
        }
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }
        return trackList(self.instance, query, result);
    });
}

mc_result MC_CALL PluginLibraryService::ReadTracks(
    void* context, const mc_track_list* tracks, const mc_track_range* range, mc_track_page** page) {
    if (!context || !tracks || !tracks->data || !range || !page || *page ||
        (range->field_count && !range->fields) || range->field_count > PTRDIFF_MAX / sizeof(*range->fields))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    auto& self = *static_cast<PluginLibraryService*>(context);
    const auto library = tracks->data->library;
    if (!library || !library->SameLibrary(*self.instance) || !library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    for (size_t i = 0; i < range->field_count; ++i) {
        if (!musik::core::ffi::valid_text(range->fields[i], false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        std::vector<std::string> fields;
        if (!range->field_count) {
            fields.emplace_back(MC_TRACK_FIELD_TITLE);
        }
        for (size_t i = 0; i < range->field_count; ++i) {
            fields.emplace_back(range->fields[i]);
        }
        auto output = std::make_unique<mc_track_page>();
        const auto& ids = tracks->data->ids;
        const size_t offset = std::min(range->offset, ids.size());
        const size_t available = ids.size() - offset;
        const size_t count = range->limit ? std::min(range->limit, available) : available;
        if (count) {
            const std::string search;
            /* explicit IDs can refer to hidden tracks, including direct audio links. */
            const TrackPageQuery query(
                search, fields, 0, count, ids.data() + offset, true, TrackVisibility::IncludeHidden);
            const auto stop = self.cancelled.get_token();
            if (!library->Service() || !library->Reader()) return MC_ERROR_UNSUPPORTED;
            auto local = std::static_pointer_cast<musik::core::library::LocalLibraryService>(library->Service());
            const auto status = local->Dispatcher().Call([&] {
                return library->Reader()->Run(query, *output, stop) ? MC_OK : MC_ERROR_IO;
            }, stop);
            if (status != MC_OK) {
                if (stop.stop_requested()) return MC_ERROR_CANCELLED;
                return status == MC_ERROR_BUSY ? MC_ERROR_IO : status;
            }
        }
        else {
            output->names = fields;
        }
        output->total = ids.size();
        *page = output.release();
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::ReadTracksAsync(void* context, const mc_track_list* tracks,
    const mc_track_range* range, mc_track_query_completion_fn completion, void* userData) {
    if (!context || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        struct Completion {
            musik::core::ffi::PluginRegistry::Capability<mc_playback_remote_factory> factory;
            mc_track_query_completion_fn callback;
            void* userData;
        };
        auto callback = std::make_unique<Completion>(Completion {
            .factory = self.factory,
            .callback = completion,
            .userData = userData,
        });
        if (self.cancelled.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        mc_request_id request = 0;
        auto* state = callback.release();
        const auto status = musik::core::ffi::read_track_list_scoped(
            &self.context, tracks, range,
            [](mc_result result, mc_track_page* page, const mc_error* error, void* data) {
                const std::unique_ptr<Completion> state(static_cast<Completion*>(data));
                state->factory.InvokeCallback("plugin page completion threw", [&](const auto&) {
                    state->callback(result, page, error, state->userData);
                });
            },
            state, &request, self.cancelled.get_token());
        if (status != MC_OK) {
            delete state;
        }
        return status;
    });
}

mc_result MC_CALL PluginLibraryService::RunQuery(
    void* context, mc_string_view queryJson, mc_library_text_fn completion, void* userData) {
    if (!context || !completion || !musik::core::ffi::valid_text(queryJson, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        const std::string input(queryJson.data, queryJson.length);
        auto& self = *static_cast<PluginLibraryService*>(context);
        std::shared_ptr<musik::core::db::ISerializableQuery> query;
        try {
            query = musik::core::library::QueryRegistry::CreateLocalQueryFor(
                input, self.instance->Service());
        }
        catch (const nlohmann::json::exception&) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        catch (const std::invalid_argument&) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!query) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (!self.instance->Service()->EnqueueAndWait(query) || query->GetStatus() != IQuery::Finished) {
            return MC_ERROR_IO;
        }
        const auto output = query->SerializeResult();
        try {
            completion(userData, { .data = output.data(), .length = output.size() });
        }
        catch (...) {
            musik::contract::Assert(false, "library query callback threw");
        }
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::ListCategoriesHost(void* context, const mc_library_scope* scope, mc_string_view field, mc_string_view filter,
    mc_track_search_mode mode, mc_category_list_completion_fn completion, void* userData) {
    if (!context || !completion || !musik::core::ffi::valid_text(field, false) ||
        !musik::core::ffi::valid_text(filter, true) ||
        (mode != MC_TRACK_SEARCH_SUBSTRING && mode != MC_TRACK_SEARCH_REGEX))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        const auto match = mode == MC_TRACK_SEARCH_REGEX ? CategoryListQuery::MatchType::Regex
                                                         : CategoryListQuery::MatchType::Substring;
        auto query = std::make_shared<CategoryListQuery>(
            match, std::string(field.data, field.length), std::string(filter.data ? filter.data : "", filter.length));
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }

        deliverCategories(*query->GetResult(), completion, userData);
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::DeletePlaylistHost(void* context, int64_t playlistId) {
    if (!context || playlistId <= 0) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        auto query = std::make_shared<DeletePlaylistQuery>(self.instance->Service(), playlistId);
        return self.instance->Service()->EnqueueAndWait(query) && query->GetStatus() == IQuery::Finished
            ? query->ResultCode()
            : MC_ERROR_IO;
    });
}

mc_result MC_CALL PluginLibraryService::ListCategoryFields(
    void* context, const mc_library_scope* scope, mc_category_fields_completion_fn completion, void* userData) {
    if (!context || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        auto query = std::make_shared<AllCategoriesQuery>();
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }
        const auto fields = query->GetResult();
        std::vector<const char*> views;
        views.reserve(fields->size());
        for (const auto& field : *fields) {
            views.push_back(field.value.c_str());
        }
        try {
            completion(MC_OK, views.data(), views.size(), nullptr, userData);
        }
        catch (...) {
            musik::contract::Assert(false, "library plugin callback threw");
        }
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::ListFilteredCategories(void* context, const mc_library_scope* scope, mc_string_view field,
    const mc_library_category_selection* selections, size_t selectionCount, mc_string_view filter,
    mc_track_search_mode mode, mc_string_view trackSearch, mc_category_list_completion_fn completion, void* userData) {
    if (!context || !completion || !musik::core::ffi::valid_text(field, false) ||
        !musik::core::ffi::valid_text(filter) || !musik::core::ffi::valid_text(trackSearch) ||
        mode > MC_TRACK_SEARCH_REGEX || !validSelections(selections, selectionCount))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        const auto match = mode == MC_TRACK_SEARCH_REGEX ? CategoryListQuery::MatchType::Regex
                                                         : CategoryListQuery::MatchType::Substring;
        auto query = std::make_shared<CategoryListQuery>(match, std::string(field.data, field.length),
            copySelections(selections, selectionCount), std::string(filter.data ? filter.data : "", filter.length));
        query->SetTrackFilter(std::string(trackSearch.data ? trackSearch.data : "", trackSearch.length));
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }

        deliverCategories(*query->GetResult(), completion, userData);
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::ListAlbumsHost(void* context, const mc_library_scope* scope, mc_string_view filter,
    const mc_library_category_selection* selections, size_t selectionCount, mc_library_album_list_fn completion,
    void* userData) {
    if (!context || !completion || !musik::core::ffi::valid_text(filter) ||
        !validSelections(selections, selectionCount))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        auto query = std::make_shared<AlbumListQuery>(
            copySelections(selections, selectionCount), std::string(filter.data ? filter.data : "", filter.length));
        if (const auto result = runScopedQuery(*self.instance, scope, query); result != MC_OK) {
            return result;
        }
        const auto values = query->GetResult();
        std::vector<std::string> titles, artists;
        titles.reserve(values->size());
        artists.reserve(values->size());
        for (size_t i = 0; i < values->size(); ++i) {
            const auto& album = values->at(i);
            titles.push_back(album.value);
            artists.push_back(AlbumText(album, MC_TRACK_FIELD_ALBUM_ARTIST));
        }
        std::vector<mc_library_album> albums;
        albums.reserve(values->size());
        for (size_t i = 0; i < values->size(); ++i) {
            const auto& album = values->at(i);
            albums.push_back({
                .id = album.id,
                .title = { .data = titles[i].data(), .length = titles[i].size() },
                .artist_id = AlbumInteger(album, MC_TRACK_FIELD_ALBUM_ARTIST_ID),
                .has_artist_id = !AlbumText(album, MC_TRACK_FIELD_ALBUM_ARTIST_ID).empty(),
                .artist = { .data = artists[i].data(), .length = artists[i].size() },
                .thumbnail_id = AlbumInteger(album, MC_TRACK_FIELD_THUMBNAIL_ID),
                .has_thumbnail_id = !AlbumText(album, MC_TRACK_FIELD_THUMBNAIL_ID).empty(),
            });
        }
        try {
            completion(userData, albums.data(), albums.size());
        }
        catch (...) {
            musik::contract::Assert(false, "library plugin callback threw");
        }
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::ReadThumbnail(
    void* context, int64_t thumbnailId, mc_thumbnail_completion_fn completion, void* userData) {
    if (!context || thumbnailId <= 0 || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        std::vector<uint8_t> bytes;
        const std::stop_token canceled;
        const auto status = musik::core::library::ReadThumbnail(*self.instance, thumbnailId, bytes, canceled);
        if (status != MC_OK) {
            return status;
        }
        try {
            completion(MC_OK, { bytes.data(), bytes.size() }, nullptr, userData);
        }
        catch (...) {
            musik::contract::Assert(false, "library plugin callback threw");
        }
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::ReadLibraryThumbnail(void* context, const mc_library* library,
    int64_t thumbnailId, mc_thumbnail_completion_fn completion, void* userData) {
    if (!context || !library || !library->instance || thumbnailId <= 0 || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        if (self.cancelled.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        if (!library->instance) {
            return MC_ERROR_UNSUPPORTED;
        }
        std::vector<uint8_t> bytes;
        const auto status =
            musik::core::library::ReadThumbnail(*library->instance, thumbnailId, bytes, self.cancelled.get_token());
        if (self.cancelled.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        if (status != MC_OK) {
            return status;
        }
        try {
            completion(MC_OK, { bytes.data(), bytes.size() }, nullptr, userData);
        }
        catch (...) {
            musik::contract::Assert(false, "library plugin callback threw");
        }
        return MC_OK;
    });
}

mc_result MC_CALL PluginLibraryService::SavePlaylistHost(
    void* context, int64_t playlistId, mc_string_view name, const int64_t* trackIds, size_t count, int64_t* savedId) {
    if (!context || playlistId < 0 || !savedId || !musik::core::ffi::valid_text(name) ||
        (playlistId == 0 && !name.length) || !musik::core::ffi::valid_ids(trackIds, count))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *savedId = 0;
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        std::vector<int64_t> tracks;
        if (count) {
            tracks.assign(trackIds, trackIds + count);
        }
        const std::string title(name.data ? name.data : "", name.length);
        auto query = playlistId ? SavePlaylistQuery::Replace(self.instance->Service(), playlistId, std::move(tracks))
                                : SavePlaylistQuery::Save(self.instance->Service(), title, std::move(tracks));
        if (!self.instance->Service()->EnqueueAndWait(query) || query->GetStatus() != IQuery::Finished) {
            return MC_ERROR_IO;
        }
        if (query->ResultCode() != MC_OK) {
            return query->ResultCode();
        }
        if (playlistId && !title.empty()) {
            query = SavePlaylistQuery::Rename(self.instance->Service(), playlistId, title);
            if (!self.instance->Service()->EnqueueAndWait(query) || query->GetStatus() != IQuery::Finished) {
                return MC_ERROR_IO;
            }
        }
        if (query->ResultCode() != MC_OK) {
            return query->ResultCode();
        }
        *savedId = playlistId ? playlistId : query->GetPlaylistId();
        return *savedId > 0 ? MC_OK : MC_ERROR_IO;
    });
}

mc_result MC_CALL PluginLibraryService::RenamePlaylistHost(void* context, int64_t playlistId, mc_string_view name) {
    if (!context || playlistId <= 0 || !musik::core::ffi::valid_text(name, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        auto query =
            SavePlaylistQuery::Rename(self.instance->Service(), playlistId, std::string(name.data, name.length));
        if (!self.instance->Service()->EnqueueAndWait(query) || query->GetStatus() != IQuery::Finished) {
            return MC_ERROR_IO;
        }
        return query->ResultCode();
    });
}

mc_result MC_CALL PluginLibraryService::AppendPlaylistHost(
    void* context, int64_t playlistId, const int64_t* trackIds, size_t count, int32_t offset) {
    if (!context || playlistId <= 0 || offset < -1 || !musik::core::ffi::valid_ids(trackIds, count)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        std::vector<int64_t> tracks;
        if (count) {
            tracks.assign(trackIds, trackIds + count);
        }
        auto query = std::make_shared<AppendPlaylistQuery>(self.instance->Service(), playlistId, std::move(tracks), offset);
        return self.instance->Service()->EnqueueAndWait(query) && query->GetStatus() == IQuery::Finished
            ? query->ResultCode()
            : MC_ERROR_IO;
    });
}

mc_result MC_CALL PluginLibraryService::RemovePlaylistEntries(
    void* context, int64_t playlistId, const mc_library_playlist_entry_key* entries, size_t count, size_t* removed) {
    if (!context || playlistId <= 0 || !removed || (count && !entries) ||
        count > static_cast<size_t>(PTRDIFF_MAX) / sizeof(*entries))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!musik::core::ffi::valid_text(entries[i].external_id, false) || entries[i].position < 0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }
    *removed = 0;
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        auto& self = *static_cast<PluginLibraryService*>(context);
        std::vector<std::string> strings;
        std::vector<const char*> ids;
        std::vector<int> positions;
        strings.reserve(count);
        ids.reserve(count);
        positions.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            strings.emplace_back(entries[i].external_id.data, entries[i].external_id.length);
            positions.push_back(entries[i].position);
        }
        for (const auto& value : strings) {
            ids.push_back(value.c_str());
        }
        auto query = std::make_shared<RemoveFromPlaylistQuery>(
            self.instance->Service(), playlistId, ids.data(), positions.data(), count);
        if (!self.instance->Service()->EnqueueAndWait(query) || query->GetStatus() != IQuery::Finished) {
            return MC_ERROR_IO;
        }
        *removed = query->GetResult();
        return query->ResultCode();
    });
}
