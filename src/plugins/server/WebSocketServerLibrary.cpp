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

#include <musikcore/common/LibraryQueryJson.h>
#include <musikcore/net/ServerWebSocketProtocol.h>
#include "WebSocketServer.h"
#include "WebSocketJson.h"
#include <musikcore/indexer.h>

#include <musikcore/playback.hpp>
#include <musikcore/plugin/library_query_names.h>
#include <unordered_set>

using namespace nlohmann;
using namespace websocket_json;
namespace wire = musik::core::net::server_websocket;

namespace {
    const std::unordered_set<std::string_view> ScopedLibraryQueries {
        MC_LIBRARY_QUERY_SEARCH_TRACKS,
        MC_LIBRARY_QUERY_CATEGORY_TRACKS,
        MC_LIBRARY_QUERY_DIRECTORY_TRACKS,
        MC_LIBRARY_QUERY_CATEGORIES,
        MC_LIBRARY_QUERY_CATEGORY_PAGE,
        MC_LIBRARY_QUERY_TRACK_PAGE,
        MC_LIBRARY_QUERY_ALBUMS,
    };

    bool regularCategory(std::string_view field) {
        return field == "album" || field == "artist" || field == "album_artist" || field == "genre" ||
            field == "directory";
    }

    std::pair<json, json> queryPredicates(const json& input) {
        json regular = json::array(), extended = json::array();
        for (const auto& predicate : input) {
            const auto field = predicate.at("category").get<std::string>();
            const auto id = predicate.at("id").get<int64_t>();
            (regularCategory(field) ? regular : extended).push_back({ field, id });
        }
        return { regular, extended };
    }

    std::string string(mc_string_view value) {
        return std::string(value.data ? value.data : "", value.length);
    }

    struct JsonRows {
        json rows = json::array();
        bool failed { false };
    };

    Page readTracks(const mc_plugin_library_service& library, const mc_track_list* tracks, size_t offset, size_t limit,
        const std::vector<const char*>* fields = nullptr) {
        auto range = mc_track_range MC_TRACK_RANGE_DEFAULT;
        range.offset = offset;
        range.limit = limit;
        range.fields = fields ? fields->data() : TrackFields;
        range.field_count = fields ? fields->size() : std::size(TrackFields);
        mc_track_page* page = nullptr;
        if (library.read_tracks(library.context, tracks, &range, &page) != MC_OK) {
            return {};
        }
        return Page(page);
    }
}

std::optional<WebSocketServer::json> WebSocketServer::RunLibraryQuery(const json& query) {
    const auto input = query.dump();
    struct Result {
        std::string text;
        bool failed = false;
    } result;
    const auto receive = [](void* data, mc_string_view text) {
        auto& result = *static_cast<Result*>(data);
        try {
            result.text.assign(text.data ? text.data : "", text.length);
        }
        catch (...) {
            result.failed = true;
        }
    };
    const auto& library = *this->context.library;
    if (library.run_query(library.context, stringView(input), receive, &result) != MC_OK || result.failed) {
        return std::nullopt;
    }
    auto output = json::parse(result.text, nullptr, false);
    return output.is_discarded() ? std::nullopt : std::optional<json>(std::move(output));
}

mc_track_list* WebSocketServer::QueryTrackList(json query) {
    const auto output = this->RunLibraryQuery(query);
    if (!output) {
        return nullptr;
    }
    const auto& values = output->at("result").at("trackList");
    const auto ids = values.is_null() ? std::vector<int64_t> {} : values.get<std::vector<int64_t>>();
    mc_track_list* tracks = nullptr;
    const auto& library = *this->context.library;
    return library.tracks_by_ids(library.context, nullptr, ids.data(), ids.size(), &tracks) == MC_OK ? tracks : nullptr;
}

void WebSocketServer::RespondWithLibraryQuery(connection_hdl connection, json& request) {
    json query;
    try {
        const auto& raw = request.at(wire::field::options).at(wire::field::raw_query_data);
        query = musik::core::ParseLibraryQueryJson(raw.get_ref<const std::string&>());
    }
    catch (const std::invalid_argument&) {
        this->RespondWithFailure(connection, request);
        return;
    }
    catch (const json::exception&) {
        this->RespondWithFailure(connection, request);
        return;
    }
    if (!query.is_object() || !query.contains("name") || !query.at("name").is_string() ||
        (query.contains("options") && !query.at("options").is_null() && !query.at("options").is_object()))
    {
        this->RespondWithFailure(connection, request);
        return;
    }
    const auto name = query.at("name").get<std::string>();
    if (ScopedLibraryQueries.contains(name) && !query["options"].contains("scope")) {
        query["options"]["scope"] = this->connections.at(connection).scope;
    }
    const auto output = this->RunLibraryQuery(query);
    if (output) {
        this->RespondWithOptions(connection, request, { { wire::field::raw_query_data, output->dump() } });
        return;
    }
    this->RespondWithFailure(connection, request);
}

bool WebSocketServer::RespondWithTracks(
    connection_hdl connection, json& request, mc_track_list* ownedTracks, int limit, int offset)
{
    musik::core::api::TrackList tracks(ownedTracks);
    if (!tracks) {
        return false;
    }
    const auto& options = request[wire::field::options];
    const size_t count = tracks.Size();
    if (options.value(wire::field::count_only, false)) {
        this->RespondWithOptions(connection, request, {
            { wire::field::data, json::array() },
            { wire::field::count, count },
        });
        return true;
    }
    if (options.contains(wire::field::fields)) {
        if (!validFields(options) || options.value(wire::field::ids_only, false)) {
            return false;
        }
        const bool fullList = request.at(wire::field::name) == wire::request::query_tracks;
        const auto start = fullList ? std::min<size_t>(offset, count) : 0;
        const auto length = std::min({ count - start, static_cast<size_t>(limit),
            static_cast<size_t>(MC_TRACK_QUERY_MAX_LIMIT) });
        json response = {
            { wire::field::data, json::array() },
            { wire::field::count, 0 },
            { wire::field::fields, options.at(wire::field::fields) },
        };
        if (length) {
            const auto fields = requestedFields(options);
            const auto page = readTracks(*this->context.library, tracks.Get(), start, length, &fields);
            if (!page) {
                return false;
            }
            response = websocket_json::pageToJson(page.get(), true);
        }
        if (fullList) {
            response[wire::field::total] = count;
        }
        response[wire::field::offset] = offset;
        response[wire::field::limit] = length;
        this->RespondWithOptions(connection, request, response);
        return true;
    }
    json data = json::array();
    if (count) {
        const auto page = readTracks(*context.library, tracks.Get(), 0, count);
        if (!page) {
            return false;
        }
        const bool idsOnly = options.value(wire::field::ids_only, false);
        for (size_t i = 0; i < mc_track_page_get_count(page.get()); ++i) {
            data.push_back(idsOnly ? json(fieldText(page.get(), i, ExternalId)) : trackToJson(page.get(), i));
        }
    }
    this->RespondWithOptions(connection, request, {
        { wire::field::data, data },
        { wire::field::count, data.size() },
        { wire::field::limit, std::max(0, limit) },
        { wire::field::offset, offset },
    });
    return true;
}

void WebSocketServer::GetLimitAndOffset(json& options, int& limit, int& offset) {
    int optionsLimit = options.value(wire::field::limit, -1);
    int optionsOffset = options.value(wire::field::offset, 0);
    if (optionsLimit != -1 && optionsOffset >= 0) {
        limit = optionsLimit;
        offset = optionsOffset;
    }
}

mc_track_list* WebSocketServer::QueryTracks(json& request, int& limit, int& offset) {
    if (!request.contains(wire::field::options)) {
        return nullptr;
    }
    auto& options = request[wire::field::options];
    this->GetLimitAndOffset(options, limit, offset);
    const bool fullList = request.at(wire::field::name) == wire::request::query_tracks &&
        (options.contains(wire::field::fields) || options.value(wire::field::count_only, false));
    if (fullList) {
        limit = options.value(wire::field::limit, -1);
        offset = options.value(wire::field::offset, 0);
        if (offset < 0 || limit < -1) {
            return nullptr;
        }
    }
    return this->QueryTrackList({
        { "name", MC_LIBRARY_QUERY_SEARCH_TRACKS },
        { "options", {
            { "filter", options.value(wire::field::filter, "") },
            { "matchType", 1 },
            { "sortType", MC_TRACK_SEARCH_ALBUM },
            { "limit", fullList ? -1 : limit },
            { "offset", fullList ? 0 : offset },
            { "scope", options.value("scope", json { { "sources", nullptr } }) },
        } },
    });
}

void WebSocketServer::RespondWithQueryTracks(connection_hdl connection, json& request) {
    if (request.find(wire::field::options) != request.end()) {
        int limit = -1, offset = 0;
        mc_track_list* tracks = this->QueryTracks(request, limit, offset);
        if (this->RespondWithTracks(connection, request, tracks, limit, offset)) {
            return;
        }
    }

    this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
}

void WebSocketServer::RespondWithQueryTracksByExternalIds(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    if (!options.contains(wire::field::external_ids) || !options[wire::field::external_ids].is_array()) {
        this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
        return;
    }
    const auto ids = options[wire::field::external_ids].get<std::vector<std::string>>();
    std::vector<mc_string_view> views;
    views.reserve(ids.size());
    for (const auto& id : ids) {
        views.push_back(stringView(id));
    }
    mc_track_list* raw = nullptr;
    const auto& library = *this->context.library;
    if (library.tracks_by_external_ids(library.context, nullptr, views.data(), views.size(), &raw) != MC_OK) {
        this->RespondWithFailure(connection, request);
        return;
    }
    musik::core::api::TrackList tracks(raw);
    json result = json::object();
    const auto count = tracks.Size();
    if (count) {
        const auto page = readTracks(library, tracks.Get(), 0, count);
        if (!page) {
            this->RespondWithFailure(connection, request);
            return;
        }
        for (size_t i = 0; i < mc_track_page_get_count(page.get()); ++i) {
            result[fieldText(page.get(), i, ExternalId)] = trackToJson(page.get(), i);
        }
    }
    this->RespondWithOptions(connection, request, { { wire::field::data, result } });
}

void WebSocketServer::RespondWithQueryAlbums(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    const auto category = options.value(wire::field::category, "");
    const auto id = options.value<int64_t>(wire::field::category_id, -1);
    json predicates = json::array();
    if (!category.empty() && id >= 0) {
        predicates.push_back({
            { "category", category },
            { "id", id },
        });
    }
    const auto [regular, extended] = queryPredicates(predicates);
    json queryOptions = {
        { "filter", options.value(wire::field::filter, "") },
        { "regularPredicateList", regular },
        { "extendedPredicateList", extended },
        { "scope", options.value("scope", json { { "sources", nullptr } }) },
    };
    for (const auto field : { wire::field::offset, wire::field::limit }) {
        if (options.contains(field)) {
            queryOptions[field] = options.at(field);
        }
    }
    const auto output = this->RunLibraryQuery({
        { "name", MC_LIBRARY_QUERY_ALBUMS },
        { "options", std::move(queryOptions) },
    });
    if (!output) {
        this->RespondWithFailure(connection, request);
        return;
    }
    json rows = json::array();
    for (const auto& album : output->at("result")) {
        rows.push_back(albumToJson(album));
    }
    json response = {
        { wire::field::category, wire::field::album },
        { wire::field::data, std::move(rows) },
    };
    if (output->contains("total")) {
        response[wire::field::total] = output->at("total");
        response[wire::field::offset] = options.at(wire::field::offset);
        response[wire::field::limit] = options.at(wire::field::limit);
    }
    this->RespondWithOptions(connection, request, response);
}

mc_track_list* WebSocketServer::QueryTracksByCategory(json& request, int& limit, int& offset) {
    if (!request.contains(wire::field::options)) {
        return nullptr;
    }
    auto& options = request[wire::field::options];
    limit = -1;
    offset = 0;
    this->GetLimitAndOffset(options, limit, offset);
    const auto category = options.value(wire::field::category, "");
    const auto id = options.value<int64_t>(wire::field::id, -1);
    if (category == "playlists" && id > 0) {
        return this->QueryTrackList({
            { "name", "GetPlaylistQuery" },
            { "options", {
                { "playlistId", id },
                { "limit", limit },
                { "offset", offset },
            } },
        });
    }
    auto predicates = options.value(wire::field::predicates, json::array());
    if (predicates.empty() && !category.empty() && id > 0) {
        predicates.push_back({
            { "category", category },
            { "id", id },
        });
    }
    const auto [regular, extended] = queryPredicates(predicates);
    return this->QueryTrackList({
        { "name", MC_LIBRARY_QUERY_CATEGORY_TRACKS },
        { "options", {
            { "filter", options.value(wire::field::filter, "") },
            { "sortType", MC_TRACK_SEARCH_ALBUM },
            { "regularPredicateList", regular },
            { "extendedPredicateList", extended },
            { "limit", limit },
            { "offset", offset },
            { "scope", options.value("scope", json { { "sources", nullptr } }) },
        } },
    });
}

void WebSocketServer::RespondWithQueryTracksByCategory(connection_hdl connection, json& request) {
    int limit, offset;

    mc_track_list* tracks = QueryTracksByCategory(request, limit, offset);

    if (tracks && this->RespondWithTracks(connection, request, tracks, limit, offset)) {
        return;
    }

    this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
}

void WebSocketServer::RespondWithListCategories(connection_hdl connection, json& request) {
    JsonRows result;
    const auto collect = [](mc_result status, const char* const* fields, size_t count,
        const mc_error*, void* data) {
        auto& output = *static_cast<JsonRows*>(data);
        try {
            if (status != MC_OK) {
                output.failed = true;
                return;
            }
            for (size_t i = 0; i < count; ++i) {
                output.rows.push_back(fields[i]);
            }
        }
        catch (...) {
            output.failed = true;
        }
    };
    const auto& library = *context.library;
    if (library.list_category_fields(library.context, nullptr, collect, &result) != MC_OK || result.failed) {
        this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
        return;
    }
    this->RespondWithOptions(connection, request, { { wire::field::data, result.rows } });
}

void WebSocketServer::RespondWithQueryCategory(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    const auto category = options.value(wire::field::category, "");
    if (category.empty()) {
        this->RespondWithFailure(connection, request);
        return;
    }
    auto predicates = options.value(wire::field::predicates, json::array());
    if (predicates.empty()) {
        const auto field = options.value(wire::field::predicate_category, "");
        const auto id = options.value<int64_t>(wire::field::predicate_id, -1);
        if (!field.empty() && id >= 0) {
            predicates.push_back({
                { "category", field },
                { "id", id },
            });
        }
    }
    const auto [regular, extended] = queryPredicates(predicates);
    const auto outputType = category == "playlists" ? 3 : (regularCategory(category) ? 1 : 2);
    json queryOptions = {
        { "trackField", category },
        { "filter", options.value(wire::field::filter, "") },
        { "matchType", 1 },
        { "outputType", outputType },
        { "regularPredicateList", regular },
        { "extendedPredicateList", extended },
        { "scope", options.value("scope", json { { "sources", nullptr } }) },
    };
    const bool paged = options.contains(wire::field::offset) || options.contains(wire::field::limit) ||
        options.contains(wire::field::anchor_id);
    if (paged) {
        for (const auto field : { wire::field::offset, wire::field::limit }) {
            if (options.contains(field)) {
                queryOptions[field] = options.at(field);
            }
        }
        queryOptions["anchorId"] = options.value(wire::field::anchor_id, json(-1));
    }
    const auto output = this->RunLibraryQuery({
        { "name", paged ? MC_LIBRARY_QUERY_CATEGORY_PAGE : MC_LIBRARY_QUERY_CATEGORIES },
        { "options", std::move(queryOptions) },
    });
    if (!output) {
        this->RespondWithFailure(connection, request);
        return;
    }
    json rows = json::array();
    for (const auto& row : output->at("result")) {
        rows.push_back({
            { wire::field::id, row.at("id") },
            { wire::field::value, row.at("value") },
        });
    }
    json response = {
        { wire::field::category, category },
        { wire::field::data, std::move(rows) },
    };
    if (paged) {
        response[wire::field::offset] = options.at(wire::field::offset);
        response[wire::field::limit] = options.at(wire::field::limit);
        response[wire::field::total] = output->at("total");
        response[wire::field::anchor_index] = output->at("anchorIndex");
    }
    this->RespondWithOptions(connection, request, response);
}

mc_track_list* WebSocketServer::ResolvePlaylistTracks(json& options) {
    const auto& library = *context.library;
    if (options.contains(wire::field::external_ids) && options[wire::field::external_ids].is_array()) {
        const auto ids = options[wire::field::external_ids].get<std::vector<std::string>>();
        std::vector<mc_string_view> views;
        views.reserve(ids.size());
        for (const auto& id : ids) {
            views.push_back(stringView(id));
        }
        mc_track_list* tracks = nullptr;
        return library.tracks_by_external_ids(library.context, nullptr, views.data(), views.size(), &tracks) == MC_OK
            ? tracks : nullptr;
    }
    if (options.contains(wire::field::subquery) && options[wire::field::subquery].is_object()) {
        auto& subquery = options[wire::field::subquery];
        subquery[wire::field::options]["scope"] = options.value("scope", json { { "sources", nullptr } });
        const auto type = subquery.value(wire::field::type, "");
        int limit = -1;
        int offset = 0;
        if (type == wire::request::query_tracks) {
            return this->QueryTracks(subquery, limit, offset);
        }
        if (type == wire::request::query_tracks_by_category) {
            return this->QueryTracksByCategory(subquery, limit, offset);
        }
    }
    return nullptr;
}

void WebSocketServer::RespondWithSavePlaylist(connection_hdl connection, json& request) {
    auto& options = request[wire::field::options];
    const auto id = options.value<int64_t>(wire::field::playlist_id, 0);
    const std::string name = options.value(wire::field::playlist_name, "");
    musik::core::api::TrackList tracks(this->ResolvePlaylistTracks(options));
    if (!tracks) {
        this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
        return;
    }
    std::vector<int64_t> ids;
    const auto count = tracks.Size();
    ids.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        ids.push_back(tracks.Id(i));
    }
    int64_t saved = 0;
    const auto& library = *context.library;
    if (library.save_playlist(library.context, id, stringView(name), ids.data(), ids.size(), &saved) == MC_OK && saved > 0) {
        this->RespondWithOptions(connection, request, { { wire::field::playlist_id, saved } });
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithRenamePlaylist(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    const auto id = options[wire::field::playlist_id].get<int64_t>();
    const auto name = options[wire::field::playlist_name].get<std::string>();
    const auto& library = *context.library;
    if (library.rename_playlist(library.context, id, stringView(name)) == MC_OK) {
        this->RespondWithSuccess(connection, request);
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithDeletePlaylist(connection_hdl connection, json& request) {
    const auto id = request[wire::field::options][wire::field::playlist_id].get<int64_t>();
    const auto& library = *context.library;
    if (library.delete_playlist(library.context, id) == MC_OK) {
        this->RespondWithSuccess(connection, request);
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithAppendToPlaylist(connection_hdl connection, json& request) {
    auto& options = request[wire::field::options];
    const auto id = options.value<int64_t>(wire::field::playlist_id, 0);
    const auto offset = options.value(wire::field::offset, -1);
    musik::core::api::TrackList tracks(this->ResolvePlaylistTracks(options));
    if (id <= 0 || !tracks) {
        this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
        return;
    }
    std::vector<int64_t> ids;
    const auto count = tracks.Size();
    ids.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        ids.push_back(tracks.Id(i));
    }
    const auto& library = *context.library;
    if (library.append_playlist(library.context, id, ids.data(), ids.size(), offset) == MC_OK) {
        this->RespondWithSuccess(connection, request);
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

namespace {
    mc_result scheduleServerIndexer(Context& context, const json& options,
        std::function<void(mc_result)> completion)
    {
        if (!context.indexer || context.indexer->struct_size < sizeof(mc_plugin_indexer_service) ||
            !context.indexer->schedule_async) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto scan = options.value(wire::field::type, std::string("reindex")) == "rebuild"
            ? MC_INDEXER_REBUILD : MC_INDEXER_SCAN_LOCAL;
        auto* pending = new std::function<void(mc_result)>(
            [&context, completion = std::move(completion)](mc_result result) {
                try {
                    completion(result);
                }
                catch (...) {
                    context.Log(MC_LOG_ERROR, "WebSocketServer", "indexer completion failed");
                    std::terminate();
                }
            });
        const auto status = context.indexer->schedule_async(
            context.indexer->context, scan, [](void* data, mc_result result) noexcept {
                std::unique_ptr<std::function<void(mc_result)>> callback(
                    static_cast<std::function<void(mc_result)>*>(data));
                (*callback)(result);
            }, pending);
        if (status != MC_OK) {
            delete pending;
        }
        return status;
    }
}

void WebSocketServer::RespondWithRunIndexer(connection_hdl connection, json& request) {
    const auto status = scheduleServerIndexer(this->context, request[wire::field::options],
        [this, connection, request](mc_result result) mutable {
            try {
                this->PostToIo([this, connection, request = std::move(request), result]() mutable {
                    const auto lock = this->connectionLock.Read();
                    const auto found = this->connections.find(connection);
                    if (found == this->connections.end() || !found->second.authenticated) {
                        return;
                    }
                    if (result == MC_OK) {
                        this->RespondWithSuccess(connection, request);
                    }
                    else {
                        this->RespondWithFailure(connection, request);
                    }
                }, connection);
            }
            catch (...) {
                this->CloseConnection(connection);
            }
        });
    if (status != MC_OK) {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithRemoveTracksFromPlaylist(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    const auto id = options.value<int64_t>(wire::field::playlist_id, 0);
    size_t removed = 0;
    if (id > 0 && options.contains(wire::field::external_ids) && options.contains(wire::field::sort_orders) &&
        options[wire::field::external_ids].is_array() && options[wire::field::sort_orders].is_array() &&
        options[wire::field::external_ids].size() == options[wire::field::sort_orders].size())
    {
        const auto ids = options[wire::field::external_ids].get<std::vector<std::string>>();
        const auto orders = options[wire::field::sort_orders].get<std::vector<int32_t>>();
        std::vector<mc_library_playlist_entry_key> entries;
        entries.reserve(ids.size());
        for (size_t i = 0; i < ids.size(); ++i) {
            entries.push_back({ .external_id = stringView(ids[i]), .position = orders[i] });
        }
        const auto& library = *context.library;
        if (library.remove_playlist_entries(library.context, id, entries.data(), entries.size(), &removed) != MC_OK) {
            this->RespondWithFailure(connection, request);
            return;
        }
    }
    this->RespondWithOptions(connection, request, { { wire::field::count, removed } });
}

void WebSocketServer::RespondWithLibraryScope(connection_hdl connection, json& request) {
    const auto& name = request.at(wire::field::name);
    const auto& options = request.at(wire::field::options);
    auto& session = this->connections.at(connection);
    if (name != wire::request::get_library_scope) {
        json next = name == wire::request::clear_library_scope ? json { { "sources", nullptr } } : options;
        if (!next.is_object()) {
            this->RespondWithFailure(connection, request);
            return;
        }
        for (auto it = next.begin(); it != next.end(); ++it) {
            if (it.key() != "sources") {
                this->RespondWithFailure(connection, request);
                return;
            }
        }
        if (next.contains("sources") && !next.at("sources").is_null()) {
            auto& sources = next.at("sources");
            if (!sources.is_array() || sources.size() > MC_LIBRARY_SCOPE_MAX_SOURCES) {
                this->RespondWithFailure(connection, request);
                return;
            }
            std::vector<int32_t> ids;
            for (const auto& source : sources) {
                if (!source.is_number_integer() || source.get<int64_t>() < 0 || source.get<int64_t>() > INT32_MAX) {
                    this->RespondWithFailure(connection, request);
                    return;
                }
                ids.push_back(source.get<int32_t>());
            }
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            next = { { "sources", ids } };
        }
        else {
            next = { { "sources", nullptr } };
        }
        if (next != session.scope) {
            session.scope = std::move(next);
            json event = {
                { wire::field::name, wire::broadcast::library_scope_changed },
                { wire::field::type, wire::type::broadcast },
                { wire::field::id, NextMessageId() },
                { wire::field::options, session.scope },
            };
            this->wss->send(connection, event.dump(), websocketpp::frame::opcode::text);
        }
    }
    this->RespondWithOptions(connection, request, session.scope);
}
