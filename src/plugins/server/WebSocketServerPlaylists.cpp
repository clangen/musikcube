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
#include <musikcore/plugin/library_query_names.h>
#include "WebSocketJson.h"
#include "WebSocketLibraryRequests.h"

#include <musikcore/library.hpp>
#include <musikcore/net/ServerWebSocketProtocol.h>

using namespace nlohmann;
using namespace websocket_json;
using namespace websocket_library;
namespace wire = musik::core::net::server_websocket;

namespace {
    std::vector<int64_t> wireTrackIds(const json& options) {
        const auto& tracks = options.at("tracks");
        return tracks.is_null() ? std::vector<int64_t>() : tracks.get<std::vector<int64_t>>();
    }
}

std::optional<json> websocket_library::queryPlaylist(const LibraryOperations& library, std::string_view name,
    const json& options) try
{
    if (name == MC_LIBRARY_QUERY_OPEN_PLAYLIST) {
        const mc_library_open_playlist payload {
            .id = options.at("playlistId").get<int64_t>(),
            .limit = options.value("limit", -1),
            .offset = options.value("offset", 0),
        };
        const musik::core::api::TrackList tracks(WaitForLibraryQuery<mc_track_list>(library,
            LibraryQuery(MC_LIBRARY_OPERATION_OPEN_PLAYLIST, payload)));
        if (tracks) {
            return trackSearchToJson(tracks.Get());
        }
        return std::nullopt;
    }
    if (name == MC_LIBRARY_QUERY_SAVE_PLAYLIST) {
        const auto& operation = options.at("op");
        if (!operation.is_number_integer() || operation < 1 || operation > 4) {
            return std::nullopt;
        }
        const auto op = operation.get<int>();
        const auto id = options.at("playlistId").get<int64_t>();
        const auto title = options.at("playlistName").get<std::string>();
        mc_result status = MC_ERROR_INTERNAL;
        std::optional<int64_t> saved;
        if (op == 2) {
            const mc_library_rename_playlist payload { .id = id, .name = stringView(title) };
            saved = WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_RENAME_PLAYLIST, payload), &status);
        }
        else {
            if ((op == 1 && id > 0) || (op != 1 && id <= 0)) {
                return std::nullopt;
            }
            const auto category = options.at("tracks").is_null()
                ? options.at("categoryType").get<std::string>() : std::string();
            const auto ids = wireTrackIds(options);
            std::optional<int32_t> ownerSource;
            if (options.contains("owner_source") && !options.at("owner_source").is_null()) {
                const auto& source = options.at("owner_source");
                if (op != 1 || !source.is_number_integer() || source < 0 || source > INT32_MAX) {
                    return std::nullopt;
                }
                ownerSource = source.get<int32_t>();
            }
            const mc_library_save_playlist payload {
                .id = op == 1 ? 0 : id,
                .name = stringView(title),
                .tracks = ids.data(),
                .count = ids.size(),
                .category = stringView(category),
                .category_id = options.at("categoryId").get<int64_t>(),
                .owner_source = ownerSource ? &*ownerSource : nullptr,
                .append = op == 4,
            };
            saved = WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_SAVE_PLAYLIST, payload), &status);
        }
        if (saved || status == MC_ERROR_INVALID_ARGUMENT || status == MC_ERROR_NOT_FOUND) {
            return json {
                { "result", saved.has_value() },
                { "playlistId", saved.value_or(id) },
                { "failure", saved ? MC_ERROR_IO : status },
            };
        }
        return std::nullopt;
    }
    if (name == MC_LIBRARY_QUERY_MOVE_PLAYLIST_ROWS || name == MC_LIBRARY_QUERY_REMOVE_PLAYLIST_ROWS) {
        const auto rows = options.at("rows").get<std::vector<size_t>>();
        const bool move = name == MC_LIBRARY_QUERY_MOVE_PLAYLIST_ROWS;
        const mc_library_playlist_rows payload {
            .id = options.at("playlistId").get<int64_t>(),
            .rows = rows.data(),
            .count = rows.size(),
            .destination = move ? options.at("destination").get<size_t>() : 0,
        };
        const auto operation = move ? MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS : MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS;
        mc_result status = MC_ERROR_INTERNAL;
        WaitForLibraryInt(library, LibraryQuery(operation, payload), &status);
        if (status == MC_OK || status == MC_ERROR_INVALID_ARGUMENT || status == MC_ERROR_NOT_FOUND) {
            return json { { "result", status } };
        }
        return std::nullopt;
    }
    std::optional<int64_t> result;
    if (name == MC_LIBRARY_QUERY_APPEND_PLAYLIST) {
        const auto ids = wireTrackIds(options);
        const mc_library_append_playlist payload {
            .id = options.at("playlistId").get<int64_t>(),
            .tracks = ids.data(),
            .count = ids.size(),
            .offset = options.at("offset").get<int32_t>(),
        };
        result = WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_APPEND_PLAYLIST, payload));
    }
    else if (name == MC_LIBRARY_QUERY_DELETE_PLAYLIST) {
        const auto id = options.at("playlistId").get<int64_t>();
        result = WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_DELETE_PLAYLIST, id));
    }
    return result ? std::optional(json { { "result", true } }) : std::nullopt;
}
catch (const json::exception&) {
    return std::nullopt;
}

mc_track_list* WebSocketServer::ResolvePlaylistTracks(json& options) {
    if (options.contains(wire::field::external_ids) && options[wire::field::external_ids].is_array()) {
        const auto ids = options[wire::field::external_ids].get<std::vector<std::string>>();
        std::vector<mc_string_view> views;
        views.reserve(ids.size());
        for (const auto& id : ids) {
            views.push_back(stringView(id));
        }
        return ResolveLibraryExternalIds(this->context.library, views.data(), views.size());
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
    const auto& library = this->context.library;
    const mc_library_save_playlist payload {
        .id = id,
        .name = stringView(name),
        .tracks = ids.data(),
        .count = ids.size(),
    };
    auto saved = WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_SAVE_PLAYLIST, payload));
    if (saved && id > 0 && !name.empty()) {
        const mc_library_rename_playlist rename { .id = id, .name = stringView(name) };
        saved = WaitForLibraryInt(library, LibraryQuery(MC_LIBRARY_OPERATION_RENAME_PLAYLIST, rename));
    }
    if (saved && *saved > 0) {
        this->RespondWithOptions(connection, request, { { wire::field::playlist_id, *saved } });
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithRenamePlaylist(connection_hdl connection, json& request) {
    const auto& options = request[wire::field::options];
    const auto id = options[wire::field::playlist_id].get<int64_t>();
    const auto name = options[wire::field::playlist_name].get<std::string>();
    const mc_library_rename_playlist payload { .id = id, .name = stringView(name) };
    if (WaitForLibraryInt(this->context.library, LibraryQuery(MC_LIBRARY_OPERATION_RENAME_PLAYLIST, payload))) {
        this->RespondWithSuccess(connection, request);
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithDeletePlaylist(connection_hdl connection, json& request) {
    const auto id = request[wire::field::options][wire::field::playlist_id].get<int64_t>();
    if (WaitForLibraryInt(this->context.library, LibraryQuery(MC_LIBRARY_OPERATION_DELETE_PLAYLIST, id))) {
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
    const mc_library_append_playlist payload {
        .id = id,
        .tracks = ids.data(),
        .count = ids.size(),
        .offset = offset,
    };
    if (WaitForLibraryInt(this->context.library, LibraryQuery(MC_LIBRARY_OPERATION_APPEND_PLAYLIST, payload))) {
        this->RespondWithSuccess(connection, request);
    }
    else {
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
        std::vector<mc_library_playlist_entry> entries;
        entries.reserve(ids.size());
        for (size_t i = 0; i < ids.size(); ++i) {
            entries.push_back({ .external_id = stringView(ids[i]), .position = orders[i] });
        }
        const mc_library_remove_playlist_entries payload {
            .id = id,
            .entries = entries.data(),
            .count = entries.size(),
        };
        const auto result = WaitForLibraryInt(this->context.library,
            LibraryQuery(MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES, payload));
        if (!result) {
            this->RespondWithFailure(connection, request);
            return;
        }
        removed = static_cast<size_t>(*result);
    }
    this->RespondWithOptions(connection, request, { { wire::field::count, removed } });
}
