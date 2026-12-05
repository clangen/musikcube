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
#include "WebSocketLibraryRequests.h"

#include <musikcore/net/ServerWebSocketProtocol.h>
#include <musikcore/plugin/library_query_names.h>

#include <musikcore/indexer.h>
#include <unordered_set>

using namespace nlohmann;
using namespace websocket_library;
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

    bool decodeScope(const json& value, std::optional<std::vector<int32_t>>& selection) {
        if (!value.is_object() || (!value.empty() && (value.size() != 1 || !value.contains("sources")))) {
            return false;
        }
        if (!value.contains("sources") || value.at("sources").is_null()) {
            return true;
        }
        const auto& array = value.at("sources");
        if (!array.is_array() || array.size() > MC_LIBRARY_SCOPE_MAX_SOURCES) {
            return false;
        }
        auto& ids = selection.emplace();
        for (const auto& id : array) {
            if (!id.is_number_integer() || id < 0 || id > INT32_MAX) {
                return false;
            }
            ids.push_back(id.get<int32_t>());
        }
        return true;
    }
}

bool websocket_library::LibraryQueryScope::Read(const json* options) {
    if (options && !decodeScope(*options, this->ids)) {
        return false;
    }
    if (this->ids) {
        this->sources.ids = this->ids->data();
        this->sources.count = this->ids->size();
        this->scope.sources = &this->sources;
    }
    return true;
}

const json* websocket_library::queryScope(const json& options) {
    const auto scope = options.find("scope");
    return scope == options.end() ? nullptr : &*scope;
}

void WebSocketServer::RespondWithLibraryQuery(connection_hdl connection, json& request) {
    auto query =
        json::parse(request[wire::field::options].value(wire::field::raw_query_data, std::string()), nullptr, false);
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
    std::optional<json> output;
    if (name == MC_LIBRARY_QUERY_SEARCH_TRACKS || name == MC_LIBRARY_QUERY_TRACK_PAGE ||
        name == MC_LIBRARY_QUERY_TRACK_METADATA_BATCH || name == MC_LIBRARY_QUERY_TRACK_METADATA ||
        name == MC_LIBRARY_QUERY_MARK_TRACK_PLAYED || name == MC_LIBRARY_QUERY_SET_TRACK_RATING ||
        name == MC_LIBRARY_QUERY_CATEGORY_TRACKS || name == MC_LIBRARY_QUERY_DIRECTORY_TRACKS)
    {
        output = queryTracks(this->context.library, query);
    }
    else if (name == MC_LIBRARY_QUERY_CATEGORIES || name == MC_LIBRARY_QUERY_CATEGORY_PAGE ||
        name == MC_LIBRARY_QUERY_ALBUMS || name == MC_LIBRARY_QUERY_ALL_CATEGORIES ||
        name == MC_LIBRARY_QUERY_SOURCES || name == MC_LIBRARY_QUERY_LYRICS)
    {
        output = queryLibraryBrowse(this->context.library, name, query.at("options"));
    }
    else {
        output = queryPlaylist(this->context.library, name, query["options"]);
    }

    if (output) {
        this->RespondWithOptions(connection, request, { { wire::field::raw_query_data, output->dump() } });
        return;
    }
    this->RespondWithFailure(connection, request);
}

namespace {
    mc_result scheduleServerIndexer(Context& context, const json& options, std::function<void(mc_result)> completion) {
        if (!context.indexer || context.indexer->struct_size < sizeof(mc_plugin_indexer_service) ||
            !context.indexer->schedule_async)
        {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto scan = options.value(wire::field::type, std::string("reindex")) == "rebuild" ? MC_INDEXER_REBUILD
                                                                                                : MC_INDEXER_SCAN_LOCAL;
        auto* pending =
            new std::function<void(mc_result)>([&context, completion = std::move(completion)](mc_result result) {
                try {
                    completion(result);
                }
                catch (...) {
                    context.Log(MC_LOG_ERROR, "WebSocketServer", "indexer completion failed");
                    std::terminate();
                }
            });
        const auto status = context.indexer->schedule_async(
            context.indexer->context, scan,
            [](void* data, mc_result result) noexcept {
                std::unique_ptr<std::function<void(mc_result)>> callback(
                    static_cast<std::function<void(mc_result)>*>(data));
                (*callback)(result);
            },
            pending);
        if (status != MC_OK) {
            delete pending;
        }
        return status;
    }
}

void WebSocketServer::RespondWithRunIndexer(connection_hdl connection, json& request) {
    const auto status = scheduleServerIndexer(
        this->context, request[wire::field::options], [this, connection, request](mc_result result) mutable {
            try {
                this->PostToIo(
                    [this, connection, request = std::move(request), result]() mutable {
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
                    },
                    connection);
            }
            catch (...) {
                this->CloseConnection(connection);
            }
        });
    if (status != MC_OK) {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithLibraryScope(connection_hdl connection, json& request) {
    const auto& name = request.at(wire::field::name);
    const auto& options = request.at(wire::field::options);
    auto& session = this->connections.at(connection);
    if (name != wire::request::get_library_scope) {
        json next = name == wire::request::clear_library_scope ? json { { "sources", nullptr } } : options;
        std::optional<std::vector<int32_t>> ids;
        if (!decodeScope(next, ids)) {
            this->RespondWithFailure(connection, request);
            return;
        }
        if (ids) {
            std::sort(ids->begin(), ids->end());
            ids->erase(std::unique(ids->begin(), ids->end()), ids->end());
            next = { { "sources", *ids } };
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
