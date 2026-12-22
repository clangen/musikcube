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

#include <musikcore/net/ServerWebSocketProtocol.h>
#include "WebSocketServer.h"
#include "WebSocketJson.h"
#include <musikcore/equalizer.h>
#include <musikcore/output.h>

#include <algorithm>
#include <array>
#include <cmath>

#include <musikcore/playback.hpp>

using namespace nlohmann;
using namespace websocket_json;
namespace wire = musik::core::net::server_websocket;

namespace {
    struct ReleaseQueue {
        void operator()(mc_play_queue* queue) const { mc_play_queue_destroy(&queue); }
    };

    using Queue = std::unique_ptr<mc_play_queue, ReleaseQueue>;

    mc_result captureQueue(mc_playback* playback, Queue& queue) {
        mc_play_queue* raw = nullptr;
        const auto status = mc_playback_get_queue(playback, &raw);
        queue.reset(raw);
        return status;
    }
}

void WebSocketServer::DispatchPlayback(std::function<mc_result(mc_playback*)> operation,
    std::function<void(mc_result)> completion, connection_hdl connection)
{
    struct Work {
        WebSocketServer* server;
        connection_hdl connection;
        std::function<mc_result(mc_playback*)> operation;
        std::function<void(mc_result)> completion;
    };
    auto work = std::unique_ptr<Work>(new Work {
        .server = this,
        .connection = connection,
        .operation = std::move(operation),
        .completion = std::move(completion),
    });
    auto* pending = work.release();
    const auto status = this->context.playback->with_playback_async(
        this->context.playback->context, [](void* data, mc_result result, mc_playback* playback) {
            std::unique_ptr<Work> work(static_cast<Work*>(data));
            {
                musik::core::api::Playback owned(playback);
                if (result == MC_OK) {
                    try {
                        result = work->operation(owned.Get());
                    }
                    catch (...) {
                        result = MC_ERROR_INTERNAL;
                    }
                }
            }
            if (!work->server->context.stopping.load()) {
                try {
                    auto completion = std::move(work->completion);
                    work->server->PostToIo([completion = std::move(completion), result] { completion(result); },
                        work->connection);
                }
                catch (...) {
                    work->server->CloseConnection(work->connection);
                }
            }
        }, pending);
    if (status != MC_OK) {
        work.reset(pending);
        auto completion = std::move(work->completion);
        try {
            this->PostToIo([completion = std::move(completion), status] { completion(status); }, connection);
        }
        catch (...) {
            this->CloseConnection(connection);
        }
    }
}

void WebSocketServer::DispatchCommand(connection_hdl connection, json request,
    std::function<mc_result(mc_playback*)> operation)
{
    this->DispatchPlayback(std::move(operation), [this, connection, request = std::move(request)](mc_result status) mutable {
        const auto lock = this->connectionLock.Read();
        const auto found = this->connections.find(connection);
        if (found == this->connections.end() || !found->second.authenticated) {
            return;
        }
        if (status == MC_OK) {
            this->RespondWithSuccess(connection, request);
        }
        else {
            this->RespondWithFailure(connection, request, status);
        }
    }, connection);
}

/* retains the request until its asynchronous track read can be sent. */
struct WebSocketServer::QueueResponse {
    WebSocketServer* owner { nullptr };
    connection_hdl connection;
    json request;
    Page page;
    size_t offset { 0 };
    int limit { 0 };
    bool idsOnly { false };
    bool serverIds { false };
    uint64_t queueVersion { 0 };
    mc_result status { MC_ERROR_INTERNAL };
};

/* a remote queue may point back here; never wait on the websocket thread for
its page. the owner callback only posts the owned result back to socket IO. */
void MC_CALL WebSocketServer::QueueResponseCompleted(mc_result status, mc_track_page* page,
    const mc_error*, void* data) noexcept
{
    std::unique_ptr<QueueResponse> reply(static_cast<QueueResponse*>(data));
    reply->page.reset(page);
    reply->status = status;
    auto& owner = *reply->owner;
    if (owner.context.stopping.load()) {
        return;
    }
    std::shared_ptr<server> current;
    {
        std::lock_guard lock(owner.serverMutex);
        current = owner.wss;
    }
    if (!current) {
        return;
    }
    const auto connection = reply->connection;
    try {
        websocketpp::lib::asio::post(current->get_io_context(), [reply = std::move(reply)]() mutable {
            auto& owner = *reply->owner;
            const auto target = reply->connection;
            if (owner.context.stopping.load()) {
                return;
            }
            try {
                const auto lock = owner.connectionLock.Read();
                const auto connection = owner.connections.find(reply->connection);
                if (connection == owner.connections.end() || !connection->second.authenticated) {
                    return;
                }
                if (reply->status != MC_OK || !reply->page) {
                    owner.RespondWithFailure(reply->connection, reply->request, reply->status);
                    return;
                }
                if (reply->request.at(wire::field::options).contains(wire::field::fields)) {
                    auto page = websocket_json::pageToJson(reply->page.get(), reply->serverIds);
                    page[wire::field::queue_version] = reply->queueVersion;
                    page[wire::field::offset] = reply->offset;
                    page[wire::field::limit] = reply->limit;
                    owner.RespondWithOptions(target, reply->request, page);
                    return;
                }
                json rows = json::array();
                const auto count = mc_track_page_get_count(reply->page.get());
                for (size_t i = 0; i < count; ++i) {
                    rows.push_back(reply->idsOnly
                        ? json(fieldText(reply->page.get(), i, ExternalId)) : trackToJson(reply->page.get(), i, reply->serverIds));
                }
                owner.RespondWithOptions(reply->connection, reply->request, {
                    { wire::field::data, rows },
                    { wire::field::count, rows.size() },
                    { wire::field::limit, reply->limit },
                    { wire::field::offset, reply->offset },
                });
            }
            catch (...) {
                /* projection can fail before a response has been built. */
                if (reply) {
                    try {
                        owner.RespondWithFailure(target, reply->request);
                        return;
                    }
                    catch (...) {
                    }
                }
                /* if even the failure cannot be sent, wake the client by closing. */
                try {
                    websocketpp::lib::error_code error;
                    owner.wss->close(target, websocketpp::close::status::internal_endpoint_error,
                        "queue response failed", error);
                }
                catch (...) {
                    owner.context.Log(MC_LOG_WARNING, TAG, "could not close client after queue response failed");
                }
            }
        });
    }
    catch (...) {
        if (!owner.context.stopping.load()) {
            try {
                websocketpp::lib::error_code error;
                current->close(connection, websocketpp::close::status::internal_endpoint_error,
                    "queue response unavailable", error);
                if (error) {
                    owner.context.Log(MC_LOG_WARNING, TAG, "could not close client after queue response failed");
                }
            }
            catch (...) {
                owner.context.Log(MC_LOG_WARNING, TAG, "could not close client after queue response failed");
            }
        }
    }
}

/* post to the network worker so the playback owner never waits for a client. */
void WebSocketServer::PostPlaybackChanged(bool queue) noexcept {
    try {
        this->PostToIo([this, queue] {
            if (queue) {
                this->BroadcastPlayQueueChanged();
                return;
            }
            {
                const auto lock = this->connectionLock.Read();
                if (this->connections.empty()) {
                    return;
                }
            }
            auto options = std::make_shared<json>();
            this->DispatchPlayback([this, options](mc_playback* playback) {
                return this->BuildPlaybackOverview(playback, *options);
            }, [this, options](mc_result result) {
                if (result != MC_OK) {
                    return;
                }
                const auto serialized = options->dump();
                if (serialized != this->lastPlaybackOverview) {
                    this->Broadcast(wire::broadcast::playback_overview_changed, *options);
                    this->lastPlaybackOverview = serialized;
                }
            });
        });
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, "could not queue playback notification");
    }
}

void WebSocketServer::RespondWithSetVolume(connection_hdl connection, json& request) {
    json& options = request[wire::field::options];
    std::string relative = options.value(wire::field::relative, "");
    const double requested = options.value(wire::field::volume, 0.0);
    this->DispatchCommand(connection, request, [relative, requested](mc_playback* playback) {
        auto playbackState = mc_playback_state MC_PLAYBACK_STATE_DEFAULT;
        const auto result = mc_playback_get_state(playback, &playbackState);
        if (result != MC_OK) {
            return result;
        }
        double volume = requested;
        if (relative == wire::value::up) {
            volume = playbackState.volume + (round(playbackState.volume * 100.0) >= 10.0 ? 0.05 : 0.01);
        }
        else if (relative == wire::value::down) {
            volume = playbackState.volume - (round(playbackState.volume * 100.0) > 10.0 ? 0.05 : 0.01);
        }
        else if (relative == wire::value::delta) {
            volume = playbackState.volume + requested;
        }
        return mc_playback_set_volume(playback, std::clamp(volume, 0.0, 1.0));
    });
}

mc_result WebSocketServer::BuildPlaybackOverview(mc_playback* playback, json& options) const {
    const auto& library = *this->context.library;
    auto playbackState = mc_playback_state MC_PLAYBACK_STATE_DEFAULT;
    auto status = mc_playback_get_state(playback, &playbackState);
    Queue queue;
    if (status == MC_OK) {
        status = captureQueue(playback, queue);
    }
    if (status != MC_OK) {
        return status;
    }
    mc_track_page* rawCurrent = nullptr;
    status = mc_playback_get_current_track_metadata(playback, &rawCurrent);
    if (status != MC_OK && status != MC_ERROR_NOT_FOUND) {
        return status;
    }
    websocket_json::Page current(rawCurrent);
    mc_track_list* rawTracks = nullptr;
    status = mc_play_queue_get_tracks(queue.get(), &rawTracks);
    if (status != MC_OK && status != MC_ERROR_NOT_FOUND) {
        return status;
    }
    musik::core::api::TrackList tracks(rawTracks);
    const int64_t* ids = nullptr;
    size_t resolvedCount = 0;
    const bool serverIds = tracks.Get() &&
        library.get_track_ids(library.context, tracks.Get(), &ids, &resolvedCount) == MC_OK;
    options = playbackOverviewToJson(playbackState, queue.get(), serverIds);
    if (current && mc_track_page_get_count(current.get())) {
        mc_track_ref* raw = nullptr;
        status = mc_playback_get_current_track(playback, &raw);
        if (status != MC_OK && status != MC_ERROR_NOT_FOUND) {
            return status;
        }
        musik::core::api::TrackRef active(raw);
        /* playback already owns this metadata; querying a remote origin here
        could wait on this same WebSocket worker. */
        const auto id = library.get_track_id(library.context, active.Get());
        options[wire::field::playing_track] = playingTrackToJson(current.get(), id);
    }
    return MC_OK;
}

bool WebSocketServer::UsesServerLibrary(const mc_play_queue* queue) const {
    if (!mc_play_queue_get_count(queue)) {
        return true;
    }
    mc_track_list* raw = nullptr;
    if (mc_play_queue_get_tracks(queue, &raw) != MC_OK) {
        return false;
    }
    musik::core::api::TrackList tracks(raw);
    const auto& library = *this->context.library;
    const int64_t* ids = nullptr;
    size_t count = 0;
    return library.get_track_ids(library.context, tracks.Get(), &ids, &count) == MC_OK;
}

mc_result WebSocketServer::EditQueue(mc_playback* playback, const std::string& name, const json& options) {
    if (name == wire::request::clear_queue) {
        return mc_playback_queue_clear(playback);
    }
    if ((name != wire::request::play_at_index && !options.contains(wire::field::queue_version)) ||
        !options.contains(wire::field::index) || !options.at(wire::field::index).is_number_unsigned() ||
        options.at(wire::field::index).get<uint64_t>() > SIZE_MAX ||
        (name == wire::request::move_queue_entry && (!options.contains(wire::field::to) || !options.at(wire::field::to).is_number_unsigned() ||
            options.at(wire::field::to).get<uint64_t>() > SIZE_MAX)))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    Queue queue;
    const auto status = captureQueue(playback, queue);
    if (status != MC_OK) {
        return status;
    }
    if (options.contains(wire::field::queue_version)) {
        if (!options.at(wire::field::queue_version).is_number_unsigned()) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (options.at(wire::field::queue_version) != mc_play_queue_get_revision(queue.get())) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
    }
    else if (!this->UsesServerLibrary(queue.get())) {
        /* Legacy clients can only play unversioned positions in the server's own library. */
        return MC_ERROR_STALE_SNAPSHOT;
    }
    const auto index = options.at(wire::field::index).get<size_t>();
    if (name == wire::request::play_at_index) {
        return mc_playback_play_queue_entry(playback, queue.get(), index);
    }
    if (name == wire::request::move_queue_entry) {
        return mc_playback_queue_move(playback, queue.get(), index, options.at(wire::field::to).get<size_t>());
    }
    return mc_playback_queue_remove(playback, queue.get(), index);
}

void WebSocketServer::RespondWithPlaybackOverview(connection_hdl connection, json& request) {
    this->DispatchPlaybackRead(connection, request, [this](mc_playback* playback, json& options) {
        return this->BuildPlaybackOverview(playback, options);
    });
}

void WebSocketServer::DispatchPlaybackRead(connection_hdl connection, json request,
    std::function<mc_result(mc_playback*, json&)> operation)
{
    auto options = std::make_shared<json>();
    this->DispatchPlayback([options, operation = std::move(operation)](mc_playback* playback) {
        return operation(playback, *options);
    }, [this, connection, request, options](mc_result status) mutable {
        const auto lock = this->connectionLock.Read();
        const auto found = this->connections.find(connection);
        if (found == this->connections.end() || !found->second.authenticated) {
            return;
        }
        if (status == MC_OK) {
            this->RespondWithOptions(connection, request, *options);
        }
        else {
            this->RespondWithFailure(connection, request, status);
        }
    }, connection);
}

void WebSocketServer::RespondWithPlayQueueTracks(connection_hdl connection, json& request) {
    const auto type = request[wire::field::options].value(wire::field::type, wire::value::live);
    if (type == wire::value::live) {
        auto queue = std::make_shared<Queue>();
        this->DispatchPlayback([queue](mc_playback* playback) {
            mc_play_queue* raw = nullptr;
            const auto status = mc_playback_get_queue(playback, &raw);
            queue->reset(raw);
            return status;
        }, [this, connection, request, queue](mc_result status) mutable {
            const auto lock = this->connectionLock.Read();
            const auto found = this->connections.find(connection);
            if (found == this->connections.end() || !found->second.authenticated) {
                return;
            }
            if (status == MC_OK) {
                this->SendQueueTracks(connection, request, queue->get());
            }
            else {
                this->RespondWithFailure(connection, request);
            }
        }, connection);
        return;
    }
    if (type == wire::value::snapshot && this->snapshots.Rejected(request[wire::field::device_id])) {
        this->RespondWithFailure(connection, request, MC_ERROR_LIBRARY_MISMATCH);
        return;
    }
    this->SendQueueTracks(connection, request,
        type == wire::value::snapshot ? this->snapshots.Get(request[wire::field::device_id]) : nullptr);
}

void WebSocketServer::ReadQueueMetadata(connection_hdl connection, json& request, const mc_track_list* tracks,
    const mc_track_range& range, bool idsOnly, bool serverIds, uint64_t queueVersion)
{
    auto reply = std::make_unique<QueueResponse>();
    reply->owner = this;
    reply->connection = connection;
    reply->request = request;
    reply->offset = range.offset;
    reply->limit = static_cast<int>(range.limit);
    reply->idsOnly = idsOnly;
    reply->serverIds = serverIds;
    reply->queueVersion = queueVersion;

    auto* pending = reply.release();
    const auto& library = *this->context.library;
    const auto status = library.read_tracks_async(library.context, tracks, &range, QueueResponseCompleted, pending);
    if (status != MC_OK) {
        std::unique_ptr<QueueResponse> rejected(pending);
        this->RespondWithFailure(connection, request, status);
    }
}

void WebSocketServer::SendQueueTracks(connection_hdl connection, json& request, const mc_play_queue* queue) {
    auto& options = request[wire::field::options];
    const auto queueVersion = queue ? mc_play_queue_get_revision(queue) : 0;
    if (options.contains(wire::field::queue_version)) {
        if (!options.at(wire::field::queue_version).is_number_unsigned()) {
            this->RespondWithFailure(connection, request, MC_ERROR_INVALID_ARGUMENT);
            return;
        }
        if (options.at(wire::field::queue_version) != queueVersion) {
            this->RespondWithFailure(connection, request, MC_ERROR_STALE_SNAPSHOT);
            return;
        }
    }
    const bool numeric = request.at(wire::field::name) == wire::request::query_play_queue_track_ids;
    const bool countOnly = options.value(wire::field::count_only, false);
    const bool idsOnly = options.value(wire::field::ids_only, false);
    const int limit = options.value(wire::field::limit, -1);
    const int offset = options.value(wire::field::offset, 0);
    const bool projected = options.contains(wire::field::fields);
    if (offset < 0 || limit < -1 || (projected && (idsOnly || numeric || !validFields(options)))) {
        this->RespondWithFailure(connection, request, MC_ERROR_INVALID_ARGUMENT);
        return;
    }
    const auto count = mc_play_queue_get_count(queue);
    if (countOnly) {
        this->RespondWithOptions(connection, request, {
            { wire::field::data, json::array() },
            { wire::field::count, count },
        });
        return;
    }
    json data = json::array();
    if (numeric && queue && count) {
        mc_track_list* raw = nullptr;
        auto status = mc_play_queue_get_tracks(queue, &raw);
        musik::core::api::TrackList tracks(raw);
        const int64_t* ids = nullptr;
        size_t size = 0;
        const auto& library = *this->context.library;
        if (status == MC_OK) {
            status = library.get_track_ids(library.context, tracks.Get(), &ids, &size);
        }
        if (status != MC_OK) {
            this->RespondWithFailure(connection, request, status);
            return;
        }
        const size_t start = std::min<size_t>(offset, size);
        const auto length = std::min({ size - start, wire::MaxPageSize, static_cast<size_t>(limit) });
        for (size_t i = 0; i < length; ++i) {
            data.push_back(ids[start + i]);
        }
    }
    else if (idsOnly && !this->UsesServerLibrary(queue)) {
        this->RespondWithFailure(connection, request, MC_ERROR_LIBRARY_MISMATCH);
        return;
    }
    else if (queue && static_cast<size_t>(offset) < count) {
        mc_track_list* raw = nullptr;
        if (mc_play_queue_get_tracks(queue, &raw) != MC_OK) {
            this->RespondWithFailure(connection, request);
            return;
        }
        musik::core::api::TrackList tracks(raw);
        const auto available = count - static_cast<size_t>(offset);
        const auto requested = limit < 0 ? available : std::min(available, static_cast<size_t>(limit));
        const auto length = std::min(requested, static_cast<size_t>(MC_TRACK_QUERY_MAX_LIMIT));
        if (length) {
            auto range = mc_track_range MC_TRACK_RANGE_DEFAULT;
            range.offset = offset;
            range.limit = length;
            range.fields = TrackFields;
            range.field_count = std::size(TrackFields);
            const auto names = requestedFields(options);
            if (projected) {
                range.fields = names.data();
                range.field_count = names.size();
            }
            const int64_t* ids = nullptr;
            size_t size = 0;
            const auto& library = *this->context.library;
            const bool serverIds = library.get_track_ids(library.context, tracks.Get(), &ids, &size) == MC_OK;
            this->ReadQueueMetadata(connection, request, tracks.Get(), range, idsOnly, serverIds, queueVersion);
            return;
        }
    }
    json response = {
        { wire::field::data, data },
        { wire::field::count, data.size() },
        { wire::field::limit, data.size() },
        { wire::field::offset, offset },
        { wire::field::queue_version, queueVersion },
    };
    if (projected) {
        response[wire::field::fields] = options.at(wire::field::fields);
        response[wire::field::total] = count;
    }
    this->RespondWithOptions(connection, request, response);
}

void WebSocketServer::RespondWithPlayTracks(connection_hdl connection, json& request) {
    auto& options = request[wire::field::options];
    const bool play = request.at(wire::field::name) == wire::request::play_tracks;
    const auto index = options.value(wire::field::index, size_t { 0 });
    const auto time = options.value(wire::field::time, 0.0);
    const auto& library = *context.library;
    mc_track_list* raw = nullptr;
    mc_result status = MC_ERROR_INVALID_ARGUMENT;
    if ((options.contains(wire::field::ids) && options.at(wire::field::ids).size() > wire::MaxCommandIds) ||
        (options.contains(wire::field::external_ids) && options.at(wire::field::external_ids).size() > wire::MaxCommandIds))
    {
        this->RespondWithFailure(connection, request, MC_ERROR_REQUEST_TOO_LARGE);
        return;
    }
    if (options.contains(wire::field::ids) && options[wire::field::ids].is_array()) {
        const auto ids = options[wire::field::ids].get<std::vector<int64_t>>();
        status = library.tracks_by_ids(library.context, nullptr, ids.data(), ids.size(), &raw);
    }
    else if (options.contains(wire::field::external_ids) && options[wire::field::external_ids].is_array()) {
        const auto ids = options[wire::field::external_ids].get<std::vector<std::string>>();
        std::vector<mc_string_view> views;
        views.reserve(ids.size());
        for (const auto& id : ids) {
            views.push_back(stringView(id));
        }
        status = library.tracks_by_external_ids(library.context, nullptr, views.data(), views.size(), &raw);
    }
    if (status != MC_OK || !raw || (play && !mc_track_list_get_count(raw))) {
        mc_track_list_destroy(&raw);
        this->RespondWithInvalidRequest(connection, request[wire::field::name], request[wire::field::id]);
        return;
    }
    this->DispatchPlayTracks(connection, request, raw, index, time);
}

/* the result must stay alive until the owner executes the playback request. */
void WebSocketServer::DispatchPlayTracks(connection_hdl connection, json request,
    mc_track_list* raw, size_t index, double time)
{
    auto tracks = std::make_shared<musik::core::api::TrackList>(musik::core::api::TrackList(raw));
    const auto& options = request.at(wire::field::options);
    if (request.at(wire::field::name) == wire::request::add_queue_tracks) {
        const auto position = options.value(wire::field::position, std::string(wire::placement::end));
        mc_playback_track_action placement = MC_PLAYBACK_TRACK_APPEND;
        if (position == wire::placement::start) {
            placement = MC_PLAYBACK_TRACK_PREPEND;
        }
        else if (position == wire::placement::after_current) {
            placement = MC_PLAYBACK_TRACK_PLAY_NEXT;
        }
        else if (position != wire::placement::end) {
            this->RespondWithFailure(connection, request, MC_ERROR_INVALID_ARGUMENT);
            return;
        }
        this->DispatchCommand(connection, std::move(request), [tracks, placement](mc_playback* playback) {
            return mc_playback_insert_result(playback, tracks->Get(), placement);
        });
        return;
    }
    if (request.at(wire::field::name) == wire::request::replace_queue_tracks) {
        std::optional<size_t> hint;
        if (options.contains(wire::field::current_queue_index)) {
            const auto& value = options.at(wire::field::current_queue_index);
            if (!value.is_number_unsigned() || value > SIZE_MAX) {
                this->RespondWithFailure(connection, request, MC_ERROR_INVALID_ARGUMENT);
                return;
            }
            hint = value.get<size_t>();
        }
        this->DispatchCommand(connection, std::move(request), [tracks, hint](mc_playback* playback) {
            return hint && *hint < tracks->Size()
                ? mc_playback_hot_swap_queue(playback, tracks->Get(), *hint)
                : mc_playback_replace_queue(playback, tracks->Get());
        });
        return;
    }
    this->DispatchCommand(connection, std::move(request), [tracks, index, time](mc_playback* playback) {
        const auto status = mc_playback_play_result(playback, tracks->Get(), index);
        return status == MC_OK && time > 0.0 ? mc_playback_seek(playback, time) : status;
    });
}

void WebSocketServer::RespondWithPlayAllTracks(connection_hdl connection, json& request) {
    auto& options = request[wire::field::options];
    const auto index = options.value(wire::field::index, size_t { 0 });
    const double time = options.value(wire::field::time, 0.0);
    int limit = -1;
    int offset = 0;
    auto* tracks = this->QueryTracks(request, limit, offset);
    if (!tracks) {
        this->RespondWithFailure(connection, request);
        return;
    }
    this->DispatchPlayTracks(connection, request, tracks, index, time);
}

void WebSocketServer::RespondWithPlaySnapshotTracks(connection_hdl connection, json& request) {
    const auto device = request[wire::field::device_id].get<std::string>();
    const auto* snapshot = this->snapshots.Get(device);
    if (this->snapshots.Rejected(device) || (snapshot && !this->UsesServerLibrary(snapshot))) {
        this->RespondWithFailure(connection, request, MC_ERROR_LIBRARY_MISMATCH);
        return;
    }
    mc_track_list* raw = nullptr;
    auto status = snapshot ? mc_play_queue_get_tracks(snapshot, &raw) : MC_ERROR_NOT_FOUND;
    if (status == MC_OK) {
        this->DispatchPlayTracks(connection, request, raw,
            request[wire::field::options].value(wire::field::index, size_t { 0 }),
            request[wire::field::options].value(wire::field::time, 0.0));
    }
    else if (!snapshot) {
        this->DispatchCommand(connection, request, [](mc_playback* playback) {
            const auto result = mc_playback_control(playback, MC_PLAYBACK_STOP);
            return result == MC_OK ? mc_playback_queue_clear(playback) : result;
        });
    }
    else {
        this->RespondWithFailure(connection, request);
    }
}

void WebSocketServer::RespondWithPlayTracksByCategory(connection_hdl connection, json& request) {
    int limit;
    int offset;
    auto* tracks = this->QueryTracksByCategory(request, limit, offset);
    if (!tracks) {
        this->RespondWithFailure(connection, request);
        return;
    }
    this->DispatchPlayTracks(connection, request, tracks,
        request[wire::field::options].value(wire::field::index, size_t { 0 }),
        request[wire::field::options].value(wire::field::time, 0.0));
}

void WebSocketServer::RespondWithCurrentTime(connection_hdl connection, json& request) {
    auto output = std::make_shared<json>();
    this->DispatchPlayback([this, output](mc_playback* playback) {
        auto playbackState = mc_playback_state MC_PLAYBACK_STATE_DEFAULT;
        const auto status = mc_playback_get_state(playback, &playbackState);
        mc_track_ref* rawTrack = nullptr;
        int64_t id = -1;
        if (status == MC_OK && mc_playback_get_current_track(playback, &rawTrack) == MC_OK) {
            musik::core::api::TrackRef track(rawTrack);
            const auto& library = *this->context.library;
            id = library.get_track_id(library.context, track.Get());
        }
        *output = {
            { wire::field::playing_current_time, playbackState.position },
            { wire::field::id, id },
        };
        return status;
    }, [this, connection, request, output](mc_result status) mutable {
        const auto lock = this->connectionLock.Read();
        const auto found = this->connections.find(connection);
        if (found == this->connections.end() || !found->second.authenticated) {
            return;
        }
        if (status == MC_OK) {
            this->RespondWithOptions(connection, request, *output);
        }
        else {
            this->RespondWithFailure(connection, request);
        }
    }, connection);
}

namespace {
    const char* gainName(mc_replay_gain_mode mode) {
        switch (mode) {
            case MC_REPLAY_GAIN_DISABLED: return "disabled";
            case MC_REPLAY_GAIN_TRACK: return "track";
            case MC_REPLAY_GAIN_ALBUM: return "album";
            default: return nullptr;
        }
    }

    bool gainMode(const std::string& text, mc_replay_gain_mode& mode) {
        if (text == "disabled") {
            mode = MC_REPLAY_GAIN_DISABLED;
        }
        else if (text == "track") {
            mode = MC_REPLAY_GAIN_TRACK;
        }
        else if (text == "album") {
            mode = MC_REPLAY_GAIN_ALBUM;
        }
        else {
            return false;
        }
        return true;
    }

    bool getGain(const mc_plugin_playback_service&, const json&, json& output) {
        mc_playback_gain_settings settings {};
        const auto status = mc_playback_get_gain_settings(&settings);
        const auto* mode = gainName(settings.replay_gain);
        if (status != MC_OK || !mode) {
            return false;
        }
        output = {
            { wire::field::replaygain_mode, mode },
            { wire::field::preamp_gain, settings.preamp_db },
        };
        return true;
    }

    bool setGain(const mc_plugin_playback_service& playback, const json& options, json&) {
        const bool hasMode = options.contains(wire::field::replaygain_mode);
        const bool hasGain = options.contains(wire::field::preamp_gain);
        mc_replay_gain_mode requestedMode {};
        double requestedGain = 0;
        if (hasMode && !gainMode(options.at(wire::field::replaygain_mode).get<std::string>(), requestedMode)) {
            return false;
        }
        if (hasGain) {
            requestedGain = options.at(wire::field::preamp_gain).get<double>();
            if (!std::isfinite(requestedGain)) {
                return false;
            }
            requestedGain = std::clamp(requestedGain, -20.0, 20.0);
        }
        mc_playback_gain_settings current {};
        if (mc_playback_get_gain_settings(&current) != MC_OK) {
            return false;
        }
        bool reload = false;
        if (hasMode && requestedMode != current.replay_gain) {
            if (mc_playback_set_replay_gain(requestedMode) != MC_OK) {
                return false;
            }
            reload = true;
        }
        if (hasGain && requestedGain != current.preamp_db) {
            if (mc_playback_set_preamp(requestedGain) != MC_OK) {
                return false;
            }
            reload = true;
        }
        return !reload || playback.reload_output(playback.context) == MC_OK;
    }

    bool getEqualizer(const mc_plugin_playback_service& playback, const json&, json& output) {
        mc_equalizer_state state MC_EQUALIZER_STATE_DEFAULT;
        const auto status = playback.get_equalizer_state(playback.context, &state);
        if (status != MC_OK) {
            return false;
        }
        json bands = json::object();
        for (const auto& band : state.bands) {
            bands[std::to_string(band.frequency)] = band.gain;
        }
        output = {
            { wire::field::enabled, state.enabled },
            { wire::field::bands, std::move(bands) },
        };
        return true;
    }

    bool setEqualizer(const mc_plugin_playback_service& playback, const json& options, json&) {
        const bool hasEnabled = options.contains(wire::field::enabled);
        const auto enabled = hasEnabled ? options.at(wire::field::enabled).get<bool>() : false;
        bool hasBands = false;
        std::array<double, MC_EQUALIZER_BAND_COUNT> gains {};
        if (options.contains(wire::field::bands)) {
            const auto& bands = options.at(wire::field::bands);
            if (bands.is_array() && bands.size() == gains.size()) {
                for (size_t i = 0; i < gains.size(); ++i) {
                    gains[i] = bands.at(i).get<double>();
                    if (!std::isfinite(gains[i]) || gains[i] < -20 || gains[i] > 20) {
                        return false;
                    }
                }
                hasBands = true;
            }
        }
        if (hasEnabled && playback.set_equalizer_enabled(playback.context, enabled) != MC_OK) {
            return false;
        }
        return !hasBands || playback.set_equalizer_gains(playback.context, gains.data(), gains.size()) == MC_OK;
    }

    struct OutputDevice {
        std::string id;
        std::string name;
    };

    struct OutputDriver {
        std::string name;
        std::vector<OutputDevice> devices;
        bool failed { false };
    };

    struct OutputConfiguration {
        std::vector<OutputDriver> drivers;
        std::string selectedDriver;
        std::string selectedDevice;
        bool failed { false };
    };


    /* copy callback-scoped views before the engine releases the snapshot. */
    void MC_CALL readOutputDrivers(void* data, const mc_output_configuration* configuration) noexcept {
        auto& output = *static_cast<OutputConfiguration*>(data);
        try {
            output.selectedDriver = configuration->selected_driver;
            output.selectedDevice = configuration->selected_device.id;
            output.drivers.reserve(configuration->driver_count);
            for (size_t i = 0; i < configuration->driver_count; ++i) {
                output.drivers.push_back({
                    .name = configuration->drivers[i],
                    .devices = {},
                    .failed = false,
                });
            }
        }
        catch (...) {
            output.failed = true;
        }
    }

    void MC_CALL readOutputDevices(void* data, const mc_output_configuration* configuration) noexcept {
        auto& output = *static_cast<OutputDriver*>(data);
        try {
            output.devices.reserve(configuration->device_count);
            for (size_t i = 0; i < configuration->device_count; ++i) {
                const auto& device = configuration->devices[i];
                output.devices.push_back({
                    .id = device.id,
                    .name = device.name,
                });
            }
        }
        catch (...) {
            /* propagate allocation failure through the surrounding owner call. */
            output.failed = true;
        }
    }

    bool listOutputs(const mc_plugin_playback_service& playback, const json&, json& output) {
        OutputConfiguration configuration;
        const auto result = playback.read_output_configuration(playback.context, readOutputDrivers, &configuration);
        if (result != MC_OK || configuration.failed) {
            return false;
        }
        for (auto& driver : configuration.drivers) {
            const auto status = playback.read_output_driver_configuration(
                playback.context, driver.name.c_str(), readOutputDevices, &driver);
            if (driver.failed) {
                return false;
            }
            if (status != MC_OK) {
                /* a device may disappear while other drivers are enumerated. */
                driver.devices.clear();
            }
        }
        json drivers = json::array();
        for (const auto& driver : configuration.drivers) {
            json devices = json::array();
            devices.push_back({
                { wire::field::device_name, "default" },
                { wire::field::device_id, "" },
            });
            for (const auto& device : driver.devices) {
                devices.push_back({
                    { wire::field::device_name, device.name },
                    { wire::field::device_id, device.id },
                });
            }
            drivers.push_back({
                { wire::field::driver_name, driver.name },
                { wire::field::devices, std::move(devices) },
            });
        }
        output = {
            { wire::field::all, std::move(drivers) },
            { wire::field::selected, {
                { wire::field::driver_name, configuration.selectedDriver },
                { wire::field::device_id, configuration.selectedDevice },
            } },
        };
        return true;
    }

    bool selectOutput(const mc_plugin_playback_service& playback, const json& options, json&) {
        const auto driver = options.value(wire::field::driver_name, std::string());
        const auto device = options.value(wire::field::device_id, std::string());
        return playback.configure_output(playback.context, driver.c_str(), device.c_str()) == MC_OK &&
            playback.reload_output(playback.context) == MC_OK;
    }

    void MC_CALL readTransport(void* data, const mc_output_configuration* configuration) {
        *static_cast<mc_output_transport*>(data) = configuration->transport;
    }

    bool getTransport(const mc_plugin_playback_service& playback, const json&, json& output) {
        mc_output_transport transport = MC_OUTPUT_GAPLESS;
        const auto status = playback.read_output_configuration(playback.context, readTransport, &transport);
        if (status != MC_OK || (transport != MC_OUTPUT_GAPLESS && transport != MC_OUTPUT_CROSSFADE)) {
            return false;
        }
        output = { { wire::field::type, transport == MC_OUTPUT_GAPLESS ? "gapless" : "crossfade" } };
        return true;
    }

    bool setTransport(const mc_plugin_playback_service&, const json& options, json&) {
        const auto type = options.value(wire::field::type, std::string());
        if (type.empty()) {
            return true;
        }
        if (type != "gapless" && type != "crossfade") {
            return false;
        }
        const auto transport = type == "gapless" ? MC_OUTPUT_GAPLESS : MC_OUTPUT_CROSSFADE;
        return mc_output_set_transport(transport) == MC_OK;
    }
}

void WebSocketServer::RespondWithControl(connection_hdl connection, json& request,
    bool (*operation)(const mc_plugin_playback_service&, const json&, json&))
{
    auto output = std::make_shared<json>();
    const auto options = request[wire::field::options];
    this->DispatchPlayback([this, output, options, operation](mc_playback*) {
        return operation(*this->context.playback, options, *output) ? MC_OK : MC_ERROR_INVALID_ARGUMENT;
    }, [this, connection, request, output](mc_result status) mutable {
        const auto lock = this->connectionLock.Read();
        const auto found = this->connections.find(connection);
        if (found == this->connections.end() || !found->second.authenticated) {
            return;
        }
        if (status != MC_OK) {
            this->RespondWithFailure(connection, request);
        }
        else if (!output->is_null()) {
            this->RespondWithOptions(connection, request, *output);
        }
        else {
            this->RespondWithSuccess(connection, request);
        }
    }, connection);
}

void WebSocketServer::RespondWithListOutputDrivers(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, listOutputs);
}

void WebSocketServer::RespondWithSetDefaultOutputDriver(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, selectOutput);
}

void WebSocketServer::RespondWithGetGainSettings(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, getGain);
}

void WebSocketServer::RespondWithSetGainSettings(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, setGain);
}

void WebSocketServer::RespondWithGetEqualizerSettings(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, getEqualizer);
}

void WebSocketServer::RespondWithSetEqualizerSettings(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, setEqualizer);
}

void WebSocketServer::RespondWithGetTransportType(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, getTransport);
}

void WebSocketServer::RespondWithSetTransportType(connection_hdl connection, json& request) {
    this->RespondWithControl(connection, request, setTransport);
}

void WebSocketServer::RespondWithSnapshotPlayQueue(connection_hdl connection, json& request) {
    auto queue = std::make_shared<Queue>();
    this->DispatchPlayback([queue](mc_playback* playback) {
        mc_play_queue* raw = nullptr;
        const auto status = mc_playback_get_queue(playback, &raw);
        queue->reset(raw);
        return status;
    }, [this, connection, request, queue](mc_result status) mutable {
        const auto lock = this->connectionLock.Read();
        const auto found = this->connections.find(connection);
        if (found == this->connections.end() || !found->second.authenticated) {
            return;
        }
        if (status == MC_OK) {
            const auto device = request[wire::field::device_id].get<std::string>();
            if (!this->UsesServerLibrary(queue->get())) {
                this->snapshots.Reject(device);
                this->RespondWithFailure(connection, request, MC_ERROR_LIBRARY_MISMATCH);
                return;
            }
            auto* raw = queue->release();
            this->snapshots.Put(device, &raw);
            this->RespondWithSuccess(connection, request);
        }
        else {
            this->RespondWithFailure(connection, request);
        }
    }, connection);
}

void WebSocketServer::BroadcastPlayQueueChanged() {
    {
        auto rl = connectionLock.Read();
        if (!this->connections.size()) {
            return;
        }
    }

    json options;
    this->Broadcast(wire::broadcast::play_queue_changed, options);
}

void WebSocketServer::RespondWithPlaybackCommand(connection_hdl connection, json& request) {
    const auto& name = request.at(wire::field::name);
    mc_playback_command command = MC_PLAYBACK_STOP;
    if (name == wire::request::pause_or_resume) {
        command = MC_PLAYBACK_TOGGLE_PAUSE;
    }
    else if (name == wire::request::pause) {
        command = MC_PLAYBACK_PAUSE;
    }
    else if (name == wire::request::resume) {
        command = MC_PLAYBACK_RESUME;
    }
    else if (name == wire::request::previous) {
        command = MC_PLAYBACK_PREVIOUS;
    }
    else if (name == wire::request::next) {
        command = MC_PLAYBACK_NEXT;
    }
    else if (name == wire::request::toggle_shuffle) {
        command = MC_PLAYBACK_TOGGLE_SHUFFLE;
    }
    else if (name == wire::request::toggle_repeat) {
        command = MC_PLAYBACK_TOGGLE_REPEAT;
    }
    else if (name == wire::request::toggle_mute) {
        command = MC_PLAYBACK_TOGGLE_MUTE;
    }
    this->DispatchCommand(connection, request, [command](mc_playback* playback) {
        return mc_playback_control(playback, command);
    });
}

void WebSocketServer::RespondWithSeek(connection_hdl connection, json& request) {
    const auto& name = request.at(wire::field::name);
    const auto& options = request.at(wire::field::options);
    const bool relative = name == wire::request::seek_relative;
    const bool fractional = relative && options.contains(wire::field::fraction);
    const auto amount = fractional ? wire::field::fraction : wire::field::delta;
    if ((fractional && options.contains(wire::field::delta)) || (!relative && (!options.contains(wire::field::position) || !options.at(wire::field::position).is_number())) ||
        (relative && (!options.contains(amount) || !options.at(amount).is_number() || options.at(amount) == 0.0)))
    {
        this->RespondWithFailure(connection, request, MC_ERROR_INVALID_ARGUMENT);
        return;
    }
    const auto value = options.value(relative ? amount : wire::field::position, 0.0);
    this->DispatchCommand(connection, request, [relative, fractional, value](mc_playback* playback) {
        auto position = value;
        if (relative) {
            auto playbackState = mc_playback_state MC_PLAYBACK_STATE_DEFAULT;
            const auto status = mc_playback_get_state(playback, &playbackState);
            if (status != MC_OK) {
                return status;
            }
            position = std::max(0.0, playbackState.position + (fractional ? value * playbackState.duration : value));
        }
        return mc_playback_seek(playback, position);
    });
}
