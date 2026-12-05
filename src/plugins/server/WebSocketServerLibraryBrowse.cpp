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

#include <musikcore/net/ServerWebSocketProtocol.h>
#include <musikcore/plugin/library_query_names.h>

using namespace nlohmann;
using namespace websocket_json;
using namespace websocket_library;
namespace wire = musik::core::net::server_websocket;

namespace {
    bool regularCategory(std::string_view field) {
        return field == "album" || field == "artist" || field == "album_artist" || field == "genre" ||
            field == "directory";
    }

    std::string string(mc_string_view value) {
        return std::string(value.data ? value.data : "", value.length);
    }

    bool readCategoryPage(const json& options, std::string_view offsetKey, std::string_view limitKey,
        size_t& offset, size_t& limit)
    {
        const auto o = options.find(offsetKey);
        const auto l = options.find(limitKey);
        if (o == options.end() || l == options.end() || !o->is_number_integer() || !l->is_number_integer() ||
            o->get<uint64_t>() > INT64_MAX || l->get<uint64_t>() == 0 ||
            l->get<uint64_t>() > MC_CATEGORY_QUERY_MAX_LIMIT)
        {
            return false;
        }
        offset = o->get<size_t>();
        limit = l->get<size_t>();
        return true;
    }

    bool readRawCategoryPredicates(const json& options, std::vector<mc_category_selection>& output) {
        for (const auto field : { "regularPredicateList", "extendedPredicateList" }) {
            const auto found = options.find(field);
            if (found == options.end() || found->is_null()) {
                continue;
            }
            if (!found->is_array() || found->size() > MC_LIBRARY_FILTER_MAX_SELECTIONS - output.size()) {
                return false;
            }
            for (const auto& value : *found) {
                if (!value.is_array() || value.size() != 2 || !value[0].is_string() ||
                    !value[1].is_number_integer() || value[1] < 0 ||
                    (value[1].is_number_unsigned() && value[1].get<uint64_t>() > INT64_MAX))
                {
                    return false;
                }
                const auto& category = value[0].get_ref<const std::string&>();
                if (std::string_view(field) == "regularPredicateList" &&
                    !regularCategory(category) && category != "duration" && category != "rating")
                {
                    return false;
                }
                output.push_back({ stringView(category), value[1].get<int64_t>() });
            }
        }
        return true;
    }

    std::optional<json> categoryFields(const LibraryOperations& library, bool raw) {
        auto request = mc_library_request MC_LIBRARY_REQUEST_DEFAULT;
        request.operation = MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS;
        return WaitForLibraryValue<json>(library, request, [raw](const mc_library_query_result& result) {
            return categoryFieldsToJson(*static_cast<const mc_library_category_fields*>(result.payload), raw);
        });
    }

    std::optional<json> categoryResults(const LibraryOperations& library, const mc_library_scope& scope,
        const mc_library_category_query& query, bool raw)
    {
        return WaitForLibraryValue<json>(library, LibraryQuery(MC_LIBRARY_OPERATION_QUERY_CATEGORIES, query, &scope),
            [raw, paged = query.limit > 0](const mc_library_query_result& result) {
                return categoryPageToJson(*static_cast<const mc_library_category_page*>(result.payload), raw, paged);
            });
    }

    std::optional<json> albumResults(const LibraryOperations& library, const mc_library_scope& scope,
        const mc_library_album_query& query, bool raw)
    {
        return WaitForLibraryValue<json>(library, LibraryQuery(MC_LIBRARY_OPERATION_LIST_ALBUMS, query, &scope),
            [raw, paged = query.limit > 0](const mc_library_query_result& result) {
                return albumListToJson(*static_cast<const mc_library_album_list*>(result.payload), raw, paged);
            });
    }
}

std::optional<json> websocket_library::queryLibraryBrowse(const LibraryOperations& library, std::string_view name, const json& options) try {
    if (name == MC_LIBRARY_QUERY_SOURCES) {
        if (options != json::object()) {
            return std::nullopt;
        }
        auto request = mc_library_request MC_LIBRARY_REQUEST_DEFAULT;
        request.operation = MC_LIBRARY_OPERATION_LIST_SOURCES;
        return WaitForLibraryValue<json>(library, request, [](const mc_library_query_result& result) {
            const auto& sources = *static_cast<const mc_library_source_list*>(result.payload);
            auto rows = json::array();
            for (size_t i = 0; i < sources.count; ++i) {
                const auto& source = sources.entries[i];
                rows.push_back({ { "id", source.id }, { "label", string(source.label) } });
            }
            return json { { "result", std::move(rows) } };
        });
    }
    if (name == MC_LIBRARY_QUERY_LYRICS) {
        const auto externalId = options.value("trackExternalId", "");
        const auto query = stringView(externalId);
        return WaitForLibraryValue<json>(library, LibraryQuery(MC_LIBRARY_OPERATION_READ_LYRICS, query),
            [](const mc_library_query_result& result) {
                return json { { "result", string(*static_cast<const mc_string_view*>(result.payload)) } };
            });
    }
    if (name == MC_LIBRARY_QUERY_ALL_CATEGORIES) {
        return options.is_object() || options.is_null() ? categoryFields(library, true) : std::nullopt;
    }
    LibraryQueryScope scope;
    std::vector<mc_category_selection> predicates;
    if (!scope.Read(queryScope(options)) || !readRawCategoryPredicates(options, predicates)) {
        return std::nullopt;
    }
    const auto filter = options.value("filter", "");
    if (name == MC_LIBRARY_QUERY_ALBUMS) {
        mc_library_album_query query {
            .name_filter = stringView(filter),
            .selections = predicates.data(),
            .selection_count = predicates.size(),
        };
        if ((options.contains("limit") || options.contains("offset")) &&
            !readCategoryPage(options, "offset", "limit", query.offset, query.limit))
        {
            return std::nullopt;
        }
        return albumResults(library, scope.scope, query, true);
    }
    const auto& field = options.at("trackField").get_ref<const std::string&>();
    const auto outputType = field == "playlists" ? 3
        : field == "duration" || field == "rating" ? 4
        : regularCategory(field) ? 1 : 2;
    if (!options.at("outputType").is_number_integer() || options.at("outputType") != outputType) {
        return std::nullopt;
    }
    const auto term = options.value("trackSearch", "");
    mc_library_category_query query {
        .field = stringView(field),
        .filter = {
            .track_filter = stringView(term),
            .track_match_mode = static_cast<mc_track_search_mode>(
                options.value("trackRegex", false) ? MC_TRACK_SEARCH_REGEX : MC_TRACK_SEARCH_SUBSTRING),
            .selections = predicates.data(),
            .selection_count = predicates.size(),
        },
        .name_filter = stringView(filter),
        .name_match_mode = static_cast<mc_track_search_mode>(
            options.value("matchType", 1) == 2 ? MC_TRACK_SEARCH_REGEX : MC_TRACK_SEARCH_SUBSTRING),
    };
    int64_t anchor = -1;
    if (name == MC_LIBRARY_QUERY_CATEGORY_PAGE) {
        const auto& value = options.at("anchorId");
        if (!readCategoryPage(options, "offset", "limit", query.offset, query.limit) ||
            !value.is_number_integer() || value < -1 ||
            (value.is_number_unsigned() && value.get<uint64_t>() > INT64_MAX))
        {
            return std::nullopt;
        }
        anchor = value.get<int64_t>();
        query.anchor_key = anchor >= 0 ? &anchor : nullptr;
    }
    return categoryResults(library, scope.scope, query, true);
}
catch (const json::exception&) {
    return std::nullopt;
}

void WebSocketServer::RespondWithQueryAlbums(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    LibraryQueryScope scope;
    const auto category = options.value(wire::field::category, "");
    const auto id = options.value<int64_t>(wire::field::category_id, -1);
    const mc_category_selection selection { stringView(category), id };
    const auto filter = options.value(wire::field::filter, "");
    mc_library_album_query query {
        .name_filter = stringView(filter),
        .selections = &selection,
        .selection_count = static_cast<size_t>(!category.empty() && id >= 0),
    };
    const bool paged = options.contains(wire::field::offset) || options.contains(wire::field::limit);
    if (!scope.Read(queryScope(options)) || (paged &&
        !readCategoryPage(options, wire::field::offset, wire::field::limit, query.offset, query.limit)))
    {
        this->RespondWithFailure(connection, request);
        return;
    }
    auto result = albumResults(this->context.library, scope.scope, query, false);
    if (!result) {
        this->RespondWithFailure(connection, request);
        return;
    }
    (*result)[wire::field::category] = wire::field::album;
    if (paged) {
        (*result)[wire::field::offset] = query.offset;
        (*result)[wire::field::limit] = query.limit;
    }
    this->RespondWithOptions(connection, request, *result);
}

void WebSocketServer::RespondWithListCategories(connection_hdl connection, json& request) {
    auto result = categoryFields(this->context.library, false);
    if (!result) {
        this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
        return;
    }
    this->RespondWithOptions(connection, request, *result);
}

void WebSocketServer::RespondWithQueryCategory(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    LibraryQueryScope scope;
    const auto category = options.value(wire::field::category, "");
    if (category.empty() || !scope.Read(queryScope(options))) {
        this->RespondWithFailure(connection, request);
        return;
    }
    const auto fallbackField = options.value(wire::field::predicate_category, "");
    const auto fallbackId = options.value<int64_t>(wire::field::predicate_id, -1);
    const auto input = options.find(wire::field::predicates);
    std::vector<mc_category_selection> predicates;
    if (input != options.end() && !input->empty()) {
        if (!input->is_array() || input->size() > MC_LIBRARY_FILTER_MAX_SELECTIONS) {
            this->RespondWithFailure(connection, request);
            return;
        }
        for (const auto& item : *input) {
            predicates.push_back({
                stringView(item.at("category").get_ref<const std::string&>()),
                item.at("id").get<int64_t>(),
            });
        }
    }
    else if (!fallbackField.empty() && fallbackId >= 0) {
        predicates.push_back({ stringView(fallbackField), fallbackId });
    }
    const auto filter = options.value(wire::field::filter, "");
    mc_library_category_query query {
        .field = stringView(category),
        .filter = {
            .selections = predicates.data(),
            .selection_count = predicates.size(),
        },
        .name_filter = stringView(filter),
        .name_match_mode = MC_TRACK_SEARCH_SUBSTRING,
    };
    const bool paged = options.contains(wire::field::offset) || options.contains(wire::field::limit) ||
        options.contains(wire::field::anchor_id);
    const auto anchor = options.value<int64_t>(wire::field::anchor_id, -1);
    if (paged) {
        if (anchor < -1 || !readCategoryPage(options, wire::field::offset, wire::field::limit, query.offset, query.limit)) {
            this->RespondWithFailure(connection, request);
            return;
        }
        query.anchor_key = anchor >= 0 ? &anchor : nullptr;
    }
    auto result = categoryResults(this->context.library, scope.scope, query, false);
    if (!result) {
        this->RespondWithFailure(connection, request);
        return;
    }
    (*result)[wire::field::category] = category;
    if (paged) {
        (*result)[wire::field::offset] = query.offset;
        (*result)[wire::field::limit] = query.limit;
    }
    this->RespondWithOptions(connection, request, *result);
}
