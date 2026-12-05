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

#include "WebSocketServer.h"
#include "WebSocketJson.h"
#include "WebSocketLibraryRequests.h"

#include <musikcore/library.hpp>
#include <musikcore/net/ServerWebSocketProtocol.h>
#include <musikcore/plugin/library_query_names.h>

using namespace nlohmann;
using namespace websocket_json;
using namespace websocket_library;
namespace wire = musik::core::net::server_websocket;

namespace {
    mc_track_list* searchTrackList(const LibraryOperations& library, mc_library_track_search payload,
        const json* wireScope)
    {
        if (payload.limit <= 0 || payload.offset < 0) {
            payload.limit = -1;
            payload.offset = 0;
        }
        return readScoped<mc_track_list>(library, MC_LIBRARY_OPERATION_TRACK_SEARCH, payload, wireScope);
    }

    mc_track_list* searchTrackList(const LibraryOperations& library, const json& options) try {
        auto payload = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
        auto& search = payload.options;
        search.filter.track_filter = stringView(options.at("filter").get_ref<const std::string&>());
        search.filter.track_match_mode = options.value("matchType", 1) == 2 ? MC_TRACK_SEARCH_REGEX : MC_TRACK_SEARCH_SUBSTRING;
        const auto& sort = options.at("sortType");
        if (!sort.is_number_integer() || sort < 0 || sort > MC_TRACK_SEARCH_DURATION) {
            return nullptr;
        }
        search.order = sort.get<mc_track_search_order>();
        std::vector<mc_category_selection> selections;
        if (options.contains("selections")) {
            const auto& entries = options.at("selections");
            if (!entries.is_array() || entries.size() > MC_LIBRARY_FILTER_MAX_SELECTIONS) {
                return nullptr;
            }
            for (const auto& entry : entries) {
                if (!entry.is_array() || entry.size() != 2 || !entry[1].is_number_integer()) {
                    return nullptr;
                }
                selections.push_back({ stringView(entry[0].get_ref<const std::string&>()), entry[1].get<int64_t>() });
            }
        }
        search.filter.selections = selections.data();
        search.filter.selection_count = selections.size();
        payload.limit = options.value("limit", -1);
        payload.offset = options.value("offset", 0);
        return searchTrackList(library, payload, queryScope(options));
    }
    catch (const json::exception&) {
        return nullptr;
    }

    Page readTracks(const LibraryOperations& library, const mc_track_list* tracks, size_t offset, size_t limit,
        const std::vector<mc_string_view>* fields = nullptr) {
        auto range = mc_track_range MC_TRACK_RANGE_DEFAULT;
        range.offset = offset;
        range.limit = limit;
        range.fields = fields ? fields->data() : TrackFields;
        range.field_count = fields ? fields->size() : std::size(TrackFields);
        const mc_library_read_track_list payload { tracks, range, true };
        return Page(WaitForLibraryQuery<mc_track_page>(library, LibraryQuery(MC_LIBRARY_OPERATION_READ_TRACK_LIST, payload)));
    }

    void appendTrackSelections(const json& entries, std::vector<mc_category_selection>& selections) {
        if (!entries.is_array() || entries.size() > MC_LIBRARY_FILTER_MAX_SELECTIONS - selections.size()) {
            throw std::invalid_argument("invalid track selections");
        }
        for (const auto& entry : entries) {
            if (!entry.is_array() || entry.size() != 2 || !entry[1].is_number_integer()) {
                throw std::invalid_argument("invalid track selection");
            }
            selections.push_back({ stringView(entry[0].get_ref<const std::string&>()), entry[1].get<int64_t>() });
        }
    }
}

std::optional<json> websocket_library::queryTracks(const LibraryOperations& library, const json& query) try {
    const auto& name = query.at("name").get_ref<const std::string&>();
    const auto& options = query.at("options");
    if (name == MC_LIBRARY_QUERY_SEARCH_TRACKS) {
        const musik::core::api::TrackList tracks(searchTrackList(library, options));
        return tracks ? std::optional(trackSearchToJson(tracks.Get())) : std::nullopt;
    }
    if (name == MC_LIBRARY_QUERY_MARK_TRACK_PLAYED) {
        const auto id = options.at("trackId").get<int64_t>();
        if (WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_MARK_TRACK_PLAYED, id))) {
            return json { { "result", true } };
        }
        return std::nullopt;
    }
    if (name == MC_LIBRARY_QUERY_SET_TRACK_RATING) {
        const mc_library_track_rating payload {
            .id = options.at("trackId").get<int64_t>(),
            .rating = options.at("rating").get<int32_t>(),
        };
        if (WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_SET_TRACK_RATING, payload))) {
            return json { { "result", true } };
        }
        return std::nullopt;
    }
    const auto scope = queryScope(options);
    if (name == MC_LIBRARY_QUERY_DIRECTORY_TRACKS) {
        const mc_library_directory_tracks payload {
            .directory = stringView(options.at("directory").get_ref<const std::string&>()),
            .filter = stringView(options.at("filter").get_ref<const std::string&>()),
            .limit = options.value("limit", -1),
            .offset = options.value("offset", 0),
        };
        const musik::core::api::TrackList tracks(
            readScoped<mc_track_list>(library, MC_LIBRARY_OPERATION_DIRECTORY_TRACKS, payload, scope));
        return tracks ? std::optional(trackSearchToJson(tracks.Get())) : std::nullopt;
    }
    if (name == MC_LIBRARY_QUERY_CATEGORY_TRACKS) {
        std::vector<mc_category_selection> selections;
        for (const auto key : { "regularPredicateList", "extendedPredicateList" }) {
            if (options.contains(key)) {
                appendTrackSelections(options.at(key), selections);
            }
        }
        const auto& sort = options.at("sortType");
        if (!sort.is_number_integer() || sort < 0 || sort > MC_TRACK_SEARCH_DURATION) {
            return std::nullopt;
        }
        const mc_library_category_tracks payload {
            .filter = {
                .track_filter = stringView(options.at("filter").get_ref<const std::string&>()),
                .track_match_mode = MC_TRACK_SEARCH_SUBSTRING,
                .selections = selections.data(),
                .selection_count = selections.size(),
            },
            .order = sort.get<mc_track_search_order>(),
            .limit = options.value("limit", -1),
            .offset = options.value("offset", 0),
        };
        const musik::core::api::TrackList tracks(
            readScoped<mc_track_list>(library, MC_LIBRARY_OPERATION_CATEGORY_TRACKS, payload, scope));
        return tracks ? std::optional(trackSearchToJson(tracks.Get())) : std::nullopt;
    }

    std::vector<mc_string_view> fields;
    if (options.contains("fields")) {
        const auto& names = options.at("fields");
        if (!names.is_array() || names.size() > MC_TRACK_QUERY_MAX_FIELDS) {
            return std::nullopt;
        }
        for (const auto& field : names) {
            fields.push_back(stringView(field.get_ref<const std::string&>()));
        }
    }
    if (name == MC_LIBRARY_QUERY_TRACK_PAGE) {
        auto payload = mc_track_query MC_TRACK_QUERY_DEFAULT;
        std::vector<mc_category_selection> selections;
        appendTrackSelections(options.at("selections"), selections);
        payload.filter.track_filter = stringView(options.at("filter").get_ref<const std::string&>());
        payload.filter.track_match_mode = options.at("regex").get<bool>() ? MC_TRACK_SEARCH_REGEX : MC_TRACK_SEARCH_SUBSTRING;
        payload.filter.selections = selections.data();
        payload.filter.selection_count = selections.size();
        payload.fields = fields.data();
        payload.field_count = fields.size();
        if (!options.at("offset").is_number_unsigned() || !options.at("limit").is_number_unsigned()) {
            return std::nullopt;
        }
        payload.offset = options.at("offset").get<size_t>();
        payload.limit = options.at("limit").get<size_t>();
        const Page page(readScoped<mc_track_page>(library, MC_LIBRARY_OPERATION_QUERY_TRACKS, payload, scope));
        return page ? std::optional(libraryTrackPageToJson(page.get(), true)) : std::nullopt;
    }

    const bool single = name == MC_LIBRARY_QUERY_TRACK_METADATA;
    if (single && !options.at("type").is_number_integer()) {
        return std::nullopt;
    }
    const auto type = single ? options.at("type").get<int>() : 0;
    if (single && type != 0 && type != 1) {
        return std::nullopt;
    }
    const bool projected = !single && !fields.empty();
    if (single && type == 1) {
        fields = { stringView(MC_TRACK_FIELD_EXTERNAL_ID), stringView(MC_TRACK_FIELD_SOURCE_ID) };
    }
    else if (!projected) {
        /* these fields are the full metadata record understood by older peers. */
        fields = {
            stringView(MC_TRACK_FIELD_TRACK), stringView(MC_TRACK_FIELD_DISC), stringView(MC_TRACK_FIELD_BPM),
            stringView(MC_TRACK_FIELD_DURATION), stringView(MC_TRACK_FIELD_FILESIZE), stringView(MC_TRACK_FIELD_TITLE),
            stringView(MC_TRACK_FIELD_FILENAME), stringView(MC_TRACK_FIELD_THUMBNAIL_ID), stringView(MC_TRACK_FIELD_ALBUM),
            stringView(MC_TRACK_FIELD_ALBUM_ARTIST), stringView(MC_TRACK_FIELD_GENRE), stringView(MC_TRACK_FIELD_ARTIST),
            stringView(MC_TRACK_FIELD_FILETIME), stringView(MC_TRACK_FIELD_VISUAL_GENRE_ID),
            stringView(MC_TRACK_FIELD_VISUAL_ARTIST_ID), stringView(MC_TRACK_FIELD_ALBUM_ARTIST_ID),
            stringView(MC_TRACK_FIELD_ALBUM_ID), stringView(MC_TRACK_FIELD_SOURCE_ID),
            stringView(MC_TRACK_FIELD_EXTERNAL_ID), stringView(MC_TRACK_FIELD_RATING),
        };
    }
    std::vector<int64_t> ids;
    if (single) {
        const auto& track = options.at("track");
        auto id = track.at("id").get<int64_t>();
        if (!id) {
            const auto externalId = track.value(MC_TRACK_FIELD_EXTERNAL_ID, "");
            const auto external = stringView(externalId);
            const musik::core::api::TrackList tracks(ResolveLibraryExternalIds(library, &external, 1));
            if (!tracks || !tracks.Size()) {
                return std::nullopt;
            }
            id = tracks.Id(0);
        }
        ids.push_back(id);
    }
    else if (options.contains("trackIds")) {
        ids = options.at("trackIds").get<std::vector<int64_t>>();
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    }
    const mc_library_read_tracks payload {
        .ids = ids.data(),
        .count = ids.size(),
        .fields = fields.data(),
        .field_count = fields.size(),
        .keep_missing = false,
        .include_hidden = !projected,
    };
    const Page page(WaitForLibraryQuery<mc_track_page>(library, LibraryQuery(MC_LIBRARY_OPERATION_READ_TRACKS, payload)));
    if (!page) {
        return std::nullopt;
    }
    auto output = libraryTrackPageToJson(page.get(), projected);
    if (projected) {
        output.at("projectedPage")["total"] = mc_track_page_get_count(page.get());
    }
    if (single) {
        auto& rows = output.at("result");
        if (rows.empty()) {
            return std::nullopt;
        }
        auto row = std::move(rows.begin().value());
        if (type == 1) {
            row.erase("replayGain");
        }
        return json { { "result", std::move(row) } };
    }
    return output;
}
catch (const json::exception&) {
    return std::nullopt;
}
catch (const std::invalid_argument&) {
    return std::nullopt;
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
            const auto page = readTracks(this->context.library, tracks.Get(), start, length, &fields);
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
        const auto page = readTracks(this->context.library, tracks.Get(), 0, count);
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
    const auto filter = options.value(wire::field::filter, "");
    auto payload = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
    payload.options.filter.track_filter = stringView(filter);
    if (!fullList) {
        payload.limit = limit;
        payload.offset = offset;
    }
    return searchTrackList(this->context.library, payload, queryScope(options));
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
    auto* raw = ResolveLibraryExternalIds(this->context.library, views.data(), views.size());
    if (!raw) {
        this->RespondWithFailure(connection, request);
        return;
    }
    musik::core::api::TrackList tracks(raw);
    json result = json::object();
    const auto count = tracks.Size();
    if (count) {
        const auto page = readTracks(this->context.library, tracks.Get(), 0, count);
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
        const mc_library_open_playlist payload { .id = id, .limit = limit, .offset = offset };
        return WaitForLibraryQuery<mc_track_list>(this->context.library,
            LibraryQuery(MC_LIBRARY_OPERATION_OPEN_PLAYLIST, payload));
    }
    std::vector<mc_category_selection> selections;
    if (const auto predicates = options.find(wire::field::predicates); predicates != options.end()) {
        if (!predicates->is_array() || predicates->size() > MC_LIBRARY_FILTER_MAX_SELECTIONS) {
            return nullptr;
        }
        for (const auto& predicate : *predicates) {
            selections.push_back({
                stringView(predicate.at("category").get_ref<const std::string&>()),
                predicate.at("id").get<int64_t>(),
            });
        }
    }
    if (selections.empty() && !category.empty() && id > 0) {
        selections.push_back({ stringView(category), id });
    }
    const auto filter = options.value(wire::field::filter, "");
    const mc_library_category_tracks payload {
        .filter = {
            .track_filter = stringView(filter),
            .track_match_mode = MC_TRACK_SEARCH_SUBSTRING,
            .selections = selections.data(),
            .selection_count = selections.size(),
        },
        .order = MC_TRACK_SEARCH_ALBUM,
        .limit = limit,
        .offset = offset,
    };
    return readScoped<mc_track_list>(this->context.library, MC_LIBRARY_OPERATION_CATEGORY_TRACKS, payload,
        queryScope(options));
}

void WebSocketServer::RespondWithQueryTracksByCategory(connection_hdl connection, json& request) {
    int limit, offset;

    mc_track_list* tracks = QueryTracksByCategory(request, limit, offset);

    if (tracks && this->RespondWithTracks(connection, request, tracks, limit, offset)) {
        return;
    }

    this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
}
