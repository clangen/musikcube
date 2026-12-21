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
#include "Constants.h"

#include <musikcore/common/version.h>
#include <musikcore/common/String.h>

using websocketpp::lib::placeholders::_1;
using websocketpp::lib::placeholders::_2;
using websocketpp::lib::bind;

using namespace nlohmann;
namespace wire = musik::core::net::server_websocket;
using namespace musik::core::sdk;

static int nextId = 0;

std::string WebSocketServer::NextMessageId() {
    return str::Format("musikcube-server-%d", ++nextId);
}

static json getEnvironment(Context& context) {
    return {
        { serverprefs::AudioEnabled, context.settings.Boolean(serverprefs::AudioEnabled.c_str()) },
        { serverprefs::AudioPort, context.settings.Integer(serverprefs::AudioPort.c_str()) },
        { wire::field::library_uuid, context.library->library_uuid },
        { wire::field::playlist_events, true },
        { wire::field::sdk_version, wire::ClientSdkVersion },
        { wire::field::app_version, MUSIKCUBE_VERSION },
        { wire::field::api_version, wire::ApiVersion }
    };
}

/* IMPLEMENTATION */

WebSocketServer::WebSocketServer(Context& context)
: context(context)
, running(false) {

}

WebSocketServer::~WebSocketServer() {
    this->Stop();
}

void WebSocketServer::Wait() {
    std::unique_lock<std::mutex> lock(this->exitMutex);
    while (this->running) {
        this->exitCondition.wait(lock);
    }
}

bool WebSocketServer::Start() {
    this->Stop();
    this->running = true;
    this->thread.reset(new std::thread(std::bind(&WebSocketServer::ThreadProc, this)));

    return true;
}

void WebSocketServer::ThreadProc() {
    try {
        auto created = std::make_shared<server>();
        created->init_asio();
        {
            std::lock_guard lock(this->serverMutex);
            this->wss = created;
        }
        if (this->context.stopping.load()) {
            created->stop();
        }

        if (context.settings.Boolean("debug")) {
            wss->get_alog().set_ostream(&std::cerr);
            wss->get_elog().set_ostream(&std::cerr);
            wss->set_access_channels(websocketpp::log::alevel::all);
            wss->clear_access_channels(websocketpp::log::alevel::frame_payload);
        }
        else {
            wss->set_access_channels(websocketpp::log::alevel::none);
            wss->clear_access_channels(websocketpp::log::alevel::none);
        }

        using namespace websocketpp::lib::asio::ip;

        const int port = context.settings.Integer(
            serverprefs::MetadataPort.c_str(), serverprefs::DefaultMetadataPort);

        const bool ipv6 = context.settings.Boolean(
            serverprefs::UseIpv6.c_str(), defaults::use_ipv6);

        wss->set_reuse_addr(true);
        wss->set_message_handler(std::bind(&WebSocketServer::OnMessage, this, wss.get(), ::_1, ::_2));
        wss->set_open_handler(std::bind(&WebSocketServer::OnOpen, this, ::_1));
        wss->set_close_handler(std::bind(&WebSocketServer::OnClose, this, ::_1));
        wss->listen(ipv6 ? tcp::v6() : tcp::v4(), port);
        wss->start_accept();

        wss->run();
    }
    catch (websocketpp::exception const & e) {
        this->context.Log(MC_LOG_ERROR, TAG, str::Format("[ThreadProc] websocketpp::exception: %s", e.what()).c_str());
    }
    catch (std::exception& e) {
        this->context.Log(MC_LOG_ERROR, TAG, str::Format("[ThreadProc] sttd::exception: %s", e.what()).c_str());
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, "[ThreadProc] unknown/unexpected exception");

    }

    {
        std::lock_guard lock(this->serverMutex);
        this->wss.reset();
    }
    this->running = false;
    this->snapshots.Reset();

    this->exitCondition.notify_all();
}

bool WebSocketServer::Stop() {
    if (this->thread) {
        std::shared_ptr<server> current;
        {
            std::lock_guard lock(this->serverMutex);
            current = this->wss;
        }
        if (current) {
            current->stop();
        }

        this->thread->join();
        this->thread.reset();
    }

    this->running = false;
    this->exitCondition.notify_all();

    return true;
}

/* run the engine operation on its owner without blocking the network thread.
the host settles accepted work before destroying this server. */

void WebSocketServer::CloseConnection(connection_hdl connection) noexcept {
    if (connection.expired()) {
        return;
    }
    try {
        std::shared_ptr<server> current;
        {
            std::lock_guard lock(this->serverMutex);
            current = this->wss;
        }
        if (current) {
            websocketpp::lib::error_code error;
            current->close(connection, websocketpp::close::status::internal_endpoint_error,
                "server response unavailable", error);
        }
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, "could not close client after response failure");
    }
}

void WebSocketServer::PostToIo(std::function<void()> operation, connection_hdl connection) noexcept {
    try {
        std::shared_ptr<server> current;
        {
            std::lock_guard lock(this->serverMutex);
            current = this->wss;
        }
        if (current && !this->context.stopping.load()) {
            websocketpp::lib::asio::post(current->get_io_context(), [this, operation = std::move(operation), connection] {
                if (!this->context.stopping.load()) {
                    try {
                        operation();
                    }
                    catch (...) {
                        this->context.Log(MC_LOG_ERROR, TAG, "network response failed");
                        this->CloseConnection(connection);
                    }
                }
            });
            return;
        }
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, "could not queue a network response");
    }
    if (!this->context.stopping.load()) {
        this->CloseConnection(connection);
    }
}

void WebSocketServer::HandleAuthentication(connection_hdl connection, json& request) {
    std::string name = request[wire::field::name];

    if (name == wire::request::authenticate) {
        std::string sent = request[wire::field::options][wire::field::password];

        std::string actual = context.settings.Text(serverprefs::Password.c_str(), defaults::password.c_str());

        if (sent == actual) {
            this->connections[connection].authenticated = true; /* mark as authed */

            this->RespondWithOptions(
                connection, request, json({
                    { wire::field::authenticated, true },
                    { wire::field::environment, getEnvironment(context) }
                }));

            return;
        }
    }

    this->wss->close(
        connection,
        websocketpp::close::status::policy_violation,
        wire::value::unauthenticated);
}

void WebSocketServer::HandleRequest(connection_hdl connection, json& request) {
    if (this->connections[connection].authenticated == false) {
        this->HandleAuthentication(connection, request);
        return;
    }

    std::string name = request[wire::field::name];
    std::string id = request[wire::field::id];

    auto deviceId = request.value(wire::field::device_id, "");
    if (deviceId.size() == 0) {
        deviceId = "default_device_id";
        request[wire::field::device_id] = deviceId;
    }

    if (!name.size() || !id.size()) {
        RespondWithInvalidRequest(connection, name, id);
    }
    else if (context.playback) {
        if (request.find(wire::field::options) == request.end()) {
            request[wire::field::options] = {};
        }

        const json& options = request[wire::field::options];

        if (name == wire::request::get_library_scope || name == wire::request::set_library_scope || name == wire::request::clear_library_scope) {
            this->RespondWithLibraryScope(connection, request);
            return;
        }
        request[wire::field::options]["scope"] = this->connections.at(connection).scope;

        if (name == wire::request::ping) {
            this->RespondWithSuccess(connection, request);
            return;
        }
        if (name == wire::request::send_raw_query) {
            this->RespondWithLibraryQuery(connection, request);
            return;
        }
        if (name == wire::request::move_queue_entry || name == wire::request::remove_queue_entry ||
            name == wire::request::clear_queue || name == wire::request::play_at_index)
        {
            this->DispatchCommand(connection, request, [name, options](mc_playback* playback) {
                return WebSocketServer::EditQueue(playback, name, options);
            });
            return;
        }
        if (name == wire::request::pause || name == wire::request::resume || name == wire::request::pause_or_resume || name == wire::request::stop ||
            name == wire::request::previous || name == wire::request::next || name == wire::request::toggle_shuffle ||
            name == wire::request::toggle_repeat || name == wire::request::toggle_mute)
        {
            this->RespondWithPlaybackCommand(connection, request);
            return;
        }
        else if (name == wire::request::set_volume) {
            this->RespondWithSetVolume(connection, request);
            return;
        }
        else if (name == wire::request::seek_to || name == wire::request::seek_relative) {
            this->RespondWithSeek(connection, request);
            return;
        }
        else if (name == wire::request::get_playback_overview) {
            RespondWithPlaybackOverview(connection, request);
            return;
        }
        else if (name == wire::request::list_categories) {
            RespondWithListCategories(connection, request);
            return;
        }
        else if (name == wire::request::query_category) {
            RespondWithQueryCategory(connection, request);
            return;
        }
        else if (name == wire::request::query_tracks) {
            RespondWithQueryTracks(connection, request);
            return;
        }
        else if (name == wire::request::query_tracks_by_category) {
            RespondWithQueryTracksByCategory(connection, request);
            return;
        }
        else if (name == wire::request::query_tracks_by_external_ids) {
            RespondWithQueryTracksByExternalIds(connection, request);
            return;
        }
        else if (name == wire::request::query_albums) {
            RespondWithQueryAlbums(connection, request);
            return;
        }
        else if (name == wire::request::query_play_queue_tracks || name == wire::request::query_play_queue_track_ids) {
            RespondWithPlayQueueTracks(connection, request);
            return;
        }
        else if (name == wire::request::play_all_tracks) {
            this->RespondWithPlayAllTracks(connection, request);
            return;
        }
        else if (name == wire::request::play_snapshot_tracks) {
            this->RespondWithPlaySnapshotTracks(connection, request);
            return;
        }
        else if (name == wire::request::play_tracks || name == wire::request::add_queue_tracks || name == wire::request::replace_queue_tracks) {
            this->RespondWithPlayTracks(connection, request);
            return;
        }
        else if (name == wire::request::play_tracks_by_category) {
            this->RespondWithPlayTracksByCategory(connection, request);
            return;
        }
        else if (name == wire::request::get_environment) {
            this->RespondWithEnvironment(connection, request);
            return;
        }
        else if (name == wire::request::get_current_time) {
            this->RespondWithCurrentTime(connection, request);
            return;
        }
        else if (name == wire::request::save_playlist) {
            this->RespondWithSavePlaylist(connection, request);
            return;
        }
        else if (name == wire::request::rename_playlist) {
            this->RespondWithRenamePlaylist(connection, request);
            return;
        }
        else if (name == wire::request::delete_playlist) {
            this->RespondWithDeletePlaylist(connection, request);
            return;
        }
        else if (name == wire::request::append_to_playlist) {
            this->RespondWithAppendToPlaylist(connection, request);
            return;
        }
        else if (name == wire::request::remove_tracks_from_playlist) {
            this->RespondWithRemoveTracksFromPlaylist(connection, request);
            return;
        }
        else if (name == wire::request::run_indexer) {
            this->RespondWithRunIndexer(connection, request);
            return;
        }
        else if (name == wire::request::list_output_drivers) {
            this->RespondWithListOutputDrivers(connection, request);
            return;
        }
        else if (name == wire::request::set_default_output_driver) {
            this->RespondWithSetDefaultOutputDriver(connection, request);
            return;
        }
        else if (name == wire::request::get_gain_settings) {
            this->RespondWithGetGainSettings(connection, request);
            return;
        }
        else if (name == wire::request::set_gain_settings) {
            this->RespondWithSetGainSettings(connection, request);
            return;
        }
        else if (name == wire::request::get_equalizer_settings) {
            this->RespondWithGetEqualizerSettings(connection, request);
            return;
        }
        else if (name == wire::request::set_equalizer_settings) {
            this->RespondWithSetEqualizerSettings(connection, request);
            return;
        }
        else if (name == wire::request::get_transport_type) {
            this->RespondWithGetTransportType(connection, request);
            return;
        }
        else if (name == wire::request::set_transport_type) {
            this->RespondWithSetTransportType(connection, request);
            return;
        }
        else if (name == wire::request::snapshot_play_queue) {
            this->RespondWithSnapshotPlayQueue(connection, request);
            return;
        }
        else if (name == wire::request::invalidate_play_queue_snapshot) {
            this->snapshots.Remove(deviceId);
            this->RespondWithSuccess(connection, request);
            return;
        }
    }

    this->RespondWithInvalidRequest(connection, name, id);
}

void WebSocketServer::PostPlaylistChanged(const mc_playlist_event& event) noexcept {
    try {
        this->PostToIo([this, type = event.type, id = event.payload.playlist_id] {
            json options = {
                { wire::field::type, wire::value::playlist },
                { wire::field::change, type },
                { wire::field::playlist_id, id },
            };
            this->Broadcast(wire::broadcast::library_changed, options);
        });
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, "could not queue playlist notification");
    }
}

void WebSocketServer::Broadcast(const std::string& name, json& options) {
    json msg;
    msg[wire::field::name] = name;
    msg[wire::field::type] = wire::type::broadcast;
    msg[wire::field::id] = NextMessageId();
    msg[wire::field::options] = options;

    std::string str = msg.dump();

    auto rl = connectionLock.Read();
    try {
        if (wss) {
            for (const auto &keyValue : this->connections) {
                if (keyValue.second.authenticated) {
                    websocketpp::lib::error_code error;
                    wss->send(keyValue.first, str, websocketpp::frame::opcode::text, error);
                    if (error) {
                        this->context.Log(MC_LOG_WARNING, TAG, "could not deliver broadcast");
                    }
                }
            }
        }
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, "broadcast failed (stale connection?)");
    }
}

void WebSocketServer::RespondWithOptions(connection_hdl connection, json& request, json& options) {
    json response = {
        { wire::field::name, request[wire::field::name] },
        { wire::field::type, wire::type::response },
        { wire::field::id, request[wire::field::id] },
        { wire::field::options, options }
    };

    wss->send(connection, response.dump().c_str(), websocketpp::frame::opcode::text);
}

void WebSocketServer::RespondWithOptions(connection_hdl connection, json& request, json&& options) {
    json response = {
        { wire::field::name, request[wire::field::name] },
        { wire::field::type, wire::type::response },
        { wire::field::id, request[wire::field::id] },
        { wire::field::options, options }
    };

    wss->send(connection, response.dump().c_str(), websocketpp::frame::opcode::text);
}

void WebSocketServer::RespondWithInvalidRequest(connection_hdl connection, const std::string& name, const std::string& id)
{
    json error = {
        { wire::field::name, name },
        { wire::field::id, id },
        { wire::field::type, wire::type::response },
        { wire::field::options, { { wire::field::error, wire::value::invalid } } },
    };

    wss->send(connection, error.dump().c_str(), websocketpp::frame::opcode::text);
}

void WebSocketServer::RespondWithSuccess(connection_hdl connection, json& request) {
    std::string name = request[wire::field::name];
    std::string id = request[wire::field::id];
    this->RespondWithSuccess(connection, name, id);
}

void WebSocketServer::RespondWithSuccess(connection_hdl connection, const std::string& name, const std::string& id)
{
    json success = {
        { wire::field::name, name },
        { wire::field::id, id },
        { wire::field::type, wire::type::response },
        { wire::field::options, { { wire::field::success, true } } },
    };

    wss->send(connection, success.dump().c_str(), websocketpp::frame::opcode::text);
}

void WebSocketServer::RespondWithFailure(connection_hdl connection, json& request, std::optional<mc_result> result) {
    json error = {
        { wire::field::name, request[wire::field::name] },
        { wire::field::id, request[wire::field::id] },
        { wire::field::type, wire::type::response },
        { wire::field::options, { { wire::field::success, false } } },
    };

    if (result) {
        error[wire::field::options][wire::field::error_code] = *result;
    }
    wss->send(connection, error.dump().c_str(), websocketpp::frame::opcode::text);
}

void WebSocketServer::RespondWithEnvironment(connection_hdl connection, json& request) {
    this->RespondWithOptions(connection, request, getEnvironment(context));
}

void WebSocketServer::OnOpen(connection_hdl connection) {
    auto wl = connectionLock.Write();
    connections[connection] = Session {};
}

void WebSocketServer::OnClose(connection_hdl connection) {
    auto wl = connectionLock.Write();
    connections.erase(connection);
}

void WebSocketServer::OnMessage(server* s, connection_hdl hdl, message_ptr msg) {
    /* shutdown will settle accepted playback commands before joining this worker. */
    if (this->context.stopping.load()) {
        return;
    }
    auto lock = this->connectionLock.Write();

    try {
        json data = json::parse(msg->get_payload());
        std::string type = data[wire::field::type];
        if (type == wire::type::request) {
            if (!data.contains(wire::field::name) || !data.at(wire::field::name).is_string() ||
                !data.contains(wire::field::id) || !data.at(wire::field::id).is_string())
            {
                this->RespondWithInvalidRequest(hdl, wire::value::invalid, wire::value::invalid);
                return;
            }
            try {
                this->HandleRequest(hdl, data);
            }
            catch (const json::exception&) {
                this->RespondWithInvalidRequest(hdl, data.at(wire::field::name), data.at(wire::field::id));
            }
        }
    }
    catch (std::exception& e) {
        this->context.Log(MC_LOG_ERROR, TAG, str::Format("OnMessage failed: %s", e.what()).c_str());
        this->RespondWithInvalidRequest(hdl, wire::value::invalid, wire::value::invalid);
    }
    catch (...) {
        this->context.Log(MC_LOG_ERROR, TAG, str::Format("message parse failed: %s", msg->get_payload().c_str()).c_str());
        this->RespondWithInvalidRequest(hdl, wire::value::invalid, wire::value::invalid);
    }
}
