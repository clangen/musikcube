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
#include <future>
#include <musikcore/net/RemotePlaybackService.h>
#include <musikcore/net/ServerWebSocketProtocol.h>
#include <musikcore/support/Messages.h>

#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/config.h>
#include <musikcore/support/Common.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/IQuery.h>
#include <musikcore/message.hpp>
#include <musikcore/common/NarrowCast.h>
#include <musikcore/debug.h>
#include <musikcore/common/HttpClient.h>
#include <websocketpp/base64/base64.hpp>

#include <chrono>
#include <charconv>
#include <cctype>
#include <optional>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif


using namespace musik::core;
using namespace musik::core::db;
using namespace musik::core::library;
using namespace musik::core::net;
using namespace musik::core::runtime;
using namespace std::chrono;
namespace wire = musik::core::net::server_websocket;

#define MESSAGE_QUERY_COMPLETED 5000
#define MESSAGE_UPDATE_CONNECTION_STATE 5002

class RemoteLibraryService::QueryCompletedMessage: public Message {
    public:
        QueryCompletedMessage(IMessageTarget* target, Query query, Callback callback)
        : Message(target, MESSAGE_QUERY_COMPLETED, 0, 0)
        , query(std::move(query))
        , callback(std::move(callback)) {}

        Query query;
        Callback callback;
};

RemoteLibraryService::RemoteLibraryService(std::string name, int id, MessageQueue* messageQueue, Scope scope,
    OptionsProvider options, uint64_t maxPendingQueries)
: LibraryService(messageQueue, scope)
, options(std::move(options))
, wsc(*this, true, maxPendingQueries)
, id(id)
, name(std::move(name))
, exit(false)
{
    if (this->messageQueue) {
        this->messageQueue->Register(this);
    }
}

RemoteLibraryService::~RemoteLibraryService() {
    this->Close();
    if (this->messageQueue) {
        this->messageQueue->Unregister(this);
    }
}

int RemoteLibraryService::Id() {
    return this->id;
}

const std::string& RemoteLibraryService::Name() {
    return this->name;
}

void RemoteLibraryService::Close() {
    this->exit = true;
    this->Disconnect();
}

bool RemoteLibraryService::IsConfigured() {
    return this->options().configured;
}

bool RemoteLibraryService::Enqueue(QueryPtr query, Callback callback) {
    return this->EnqueueAndWait(std::move(query), 0, std::move(callback));
}

bool RemoteLibraryService::EnqueueAndWait(QueryPtr query, size_t timeoutMs, Callback callback) {
    return this->EnqueueForConnection(this->wsc.ConnectionVersion(), std::move(query), std::move(callback), timeoutMs);
}

bool RemoteLibraryService::EnqueueForConnection(
    StateVersion connection, QueryPtr query, Callback callback, size_t timeoutMs)
{
    const auto command = std::dynamic_pointer_cast<ISerializableQuery>(query);
    if (!command || this->exit) {
        return false;
    }

    const auto done = timeoutMs ? std::make_shared<std::promise<void>>() : nullptr;
    auto completion = [this, command, callback = std::move(callback), done](Client::QueryError) {
        if (this->messageQueue) {
            this->messageQueue->Post(std::make_shared<QueryCompletedMessage>(this, command, callback));
        }
        else {
            this->QueryCompleted.Publish(command.get());
            if (callback) {
                callback(command);
            }
        }
        if (done) {
            done->set_value();
        }
    };

    if (this->wsc.EnqueueQuery(command, connection, completion) != MC_OK) {
        command->Invalidate();
        completion(Client::QueryError::Disconnected);
    }
    if (done) {
        auto result = done->get_future();
        if (timeoutMs == kWaitIndefinite) {
            result.wait();
        }
        else {
            result.wait_for(milliseconds(timeoutMs));
        }
    }
    return true;
}

musik::core::Indexer* RemoteLibraryService::Indexer() {
    return nullptr;
}

/* IMessageTarget */

void RemoteLibraryService::ProcessMessage(musik::core::runtime::IMessage &message) {
    if (message.Type() == MESSAGE_QUERY_COMPLETED) {
        auto& completed = static_cast<QueryCompletedMessage&>(message);
        this->QueryCompleted.Publish(completed.query.get());
        if (completed.callback) {
            completed.callback(completed.query);
        }
    }
    else if (message.Type() == MESSAGE_UPDATE_CONNECTION_STATE) {
        const auto updatedState = static_cast<ConnectionState>(message.UserData1());
        this->connectionState = updatedState;
        this->ConnectionStateChanged.Publish(this->connectionState);
    }
}

/* WebSocketClient::Listener */

void RemoteLibraryService::OnClientStateChanged(Client* client, State newState, State oldState) {
    static std::map<State, ConnectionState> kConnectionStateMap = {
        { State::Disconnected, ConnectionState::Disconnected },
        { State::Disconnecting, ConnectionState::Disconnected },
        { State::Connecting, ConnectionState::Connecting },
        { State::Authenticating, ConnectionState::Connecting },
        { State::Connected, ConnectionState::Connected },
    };

    const auto reported = newState == State::Disconnected &&
        client->LastConnectionError() == Client::ConnectionError::InvalidPassword
        ? ConnectionState::AuthenticationFailure
        : kConnectionStateMap.at(newState);
    if (this->messageQueue) {
        this->messageQueue->Post(Message::Create(this, MESSAGE_UPDATE_CONNECTION_STATE, static_cast<int>(reported)));
    }
    else {
        this->connectionState = reported;
        this->ConnectionStateChanged.Publish(reported);
    }
    if (newState == State::Connecting || newState == State::Connected || newState == State::Disconnected) {
        this->NotifyPlayback();
    }
}

void RemoteLibraryService::OnClientMessage(const nlohmann::json& message) {
    if (IsLibraryChanged(message)) {
        this->NotifyLibrary(message);
    }
    else if (RemotePlaybackService::IsPlaybackMessage(message)) {
        this->NotifyPlayback(&message);
    }
}

bool RemoteLibraryService::IsLibraryChanged(const nlohmann::json& message) {
    return message.at(wire::field::type) == wire::type::broadcast &&
        message.at(wire::field::name) == wire::broadcast::library_changed;
}

void RemoteLibraryService::NotifyLibrary(const nlohmann::json& message) {
    const auto info = this->wsc.GetConnectionInfo();
    const auto options = message.find(wire::field::options);
    if (info.state != State::Connected || !info.playlistEvents || options == message.end() ||
        !options->is_object() || !options->contains(wire::field::type) ||
        options->at(wire::field::type) != wire::value::playlist)
    {
        return;
    }
    const auto change = options->find(wire::field::change);
    const auto id = options->find(wire::field::playlist_id);
    if (change == options->end() || !change->is_number_integer() || id == options->end() ||
        !id->is_number_integer() || id->get<int64_t>() <= 0)
    {
        return;
    }
    int type;
    switch (change->get<int64_t>()) {
        case MC_PLAYLIST_CONTENTS_CHANGED:
            type = message::PlaylistModified;
            break;
        case MC_PLAYLIST_CREATED:
            type = message::PlaylistCreated;
            break;
        case MC_PLAYLIST_RENAMED:
            type = message::PlaylistRenamed;
            break;
        case MC_PLAYLIST_DELETED:
            type = message::PlaylistDeleted;
            break;
        default:
            return;
    }
    this->LibraryChanged.Publish(type, id->get<int64_t>());
}

void RemoteLibraryService::OnClientKeepAliveTick() {
    this->NotifyPlayback();
}

void RemoteLibraryService::ObservePlayback(const std::shared_ptr<net::RemotePlaybackService>& observer) {
    {
        std::lock_guard lock(this->playbackMutex);
        this->playbackObservers.emplace_back(observer);
    }
    observer->Update(this->wsc, nullptr);
}

void RemoteLibraryService::NotifyPlayback(const nlohmann::json* message) {
    std::vector<std::shared_ptr<RemotePlaybackService>> observers;
    {
        std::lock_guard lock(this->playbackMutex);
        std::erase_if(this->playbackObservers, [&](const auto& weak) {
            if (auto observer = weak.lock()) {
                observers.push_back(std::move(observer));
                return false;
            }
            return true;
        });
    }
    for (const auto& observer : observers) {
        observer->Update(this->wsc, message);
    }
}

RemoteLibraryService::ConnectionOptions RemoteLibraryService::MediaOptions() const {
    /* a settings edit must never redirect an authenticated library's track
    and artwork IDs. encoding preferences can change between tracks. */
    auto current = this->options();
    std::lock_guard lock(this->optionsMutex);
    if (!this->connectionOptions) {
        return current;
    }
    auto config = *this->connectionOptions;
    config.transcodeUnrecognizedOnly = current.transcodeUnrecognizedOnly;
    config.transcoderBitrate = current.transcoderBitrate;
    config.transcoderFormat = std::move(current.transcoderFormat);
    return config;
}

std::string RemoteLibraryService::GetTrackUri(int64_t trackId, const std::string& originalUri) {
    /* a local filename can contain a literal # or ?. only strip parameters from URLs. */
    std::string_view pathPart = originalUri;
    if (pathPart.find("://") != std::string_view::npos) {
        pathPart = pathPart.substr(0, pathPart.find_first_of("?#"));
    }
    const auto filename = pathPart.substr(pathPart.find_last_of("/\\") + 1);
    const auto dot = filename.rfind('.');
    const auto extension = dot != std::string_view::npos && dot > 0
        ? filename.substr(dot + 1)
        : std::string_view {};
    std::string type = extension.empty() ? ".mp3" : "." + std::string(extension);

    const auto config = this->MediaOptions();
    const std::string scheme = config.httpTls ? "https://" : "http://";
    std::string uri = scheme + config.host + ":" + std::to_string(config.httpPort) +
        "/audio/id/" + std::to_string(trackId);

    if (config.transcoderBitrate > 0 && config.transcoderBitrate <= MaxTranscoderBitrateKbps &&
        !config.transcoderFormat.empty() &&
        (!config.transcodeUnrecognizedOnly || !musik::core::plugin::RecognizesAudioExtension(originalUri, extension)))
    {
        uri += "?bitrate=" + std::to_string(config.transcoderBitrate) + "&format=" + config.transcoderFormat;
        type = "." + config.transcoderFormat;
    }

    nlohmann::json path = {
        { "uri", uri },
        { "originalUri", originalUri },
        { "type", type },
        { "password", config.password },
        { "allowUntrustedCertificate", config.httpTls && config.httpTlsAllowUntrustedCertificate }
    };

    return "musikcore://remote-track/" + path.dump();
}

bool RemoteLibraryService::ReadThumbnail(int64_t id, std::vector<uint8_t>& bytes, size_t limit,
    std::stop_token canceled)
{
    struct Sink {
        std::vector<uint8_t>* bytes { nullptr };
        size_t limit { 0 };
        bool good { true };

        Sink& write(const char* data, size_t size) {
            if (this->bytes->size() > this->limit || size > this->limit - this->bytes->size()) {
                this->good = false;
                return *this;
            }
            const auto* begin = reinterpret_cast<const uint8_t*>(data);
            this->bytes->insert(this->bytes->end(), begin, begin + size);
            return *this;
        }

        explicit operator bool() const { return this->good; }
    };
    using Client = musik::core::sdk::HttpClient<Sink>;
    const auto config = this->MediaOptions();
    const auto host = config.host.find(':') == std::string::npos ? config.host : "[" + config.host + "]";
    const auto uri = (config.httpTls ? "https://" : "http://") + host + ":" +
        std::to_string(config.httpPort) + "/thumbnail/" + std::to_string(id);
    auto client = Client::Create(Sink { &bytes, limit });
    std::optional<uint64_t> length;
    int response = 0;
    bool success = false;
    client->Url(uri).Cancellation(canceled)
        .VerifyTls(true).AllowUntrustedAuthority(config.httpTlsAllowUntrustedCertificate)
        .FollowRedirects(false)
        .Header("Authorization", "Basic " + websocketpp::base64_encode("default:" + config.password))
        .Headers([&](std::string key, std::string value) {
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (key == "content-length") {
                uint64_t parsed = 0;
                const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
                if (result.ec == std::errc() && result.ptr == value.data() + value.size()) {
                    length = parsed;
                }
            }
        })
        .Run([&](Client*, int code, bool ok) { response = code; success = ok; });
    if (response == 404) {
        bytes.clear();
        return true;
    }
    return response == 200 && success && (!length || *length == bytes.size());
}

/* RemoteLibraryService */

const net::WebSocketClient& RemoteLibraryService::WebSocketClient() const {
    return this->wsc;
}

void RemoteLibraryService::Connect() {
    if (this->exit) {
        return;
    }

    const auto config = this->options();
    {
        std::lock_guard lock(this->optionsMutex);
        if (this->connectionOptions && this->wsc.ConnectionState() == State::Connected) {
            return;
        }
        this->connectionOptions = config;
    }
    this->wsc.Connect(config.host, config.websocketPort, config.password,
        config.websocketTls, config.latencyTimeoutMs, config.ignoreVersionMismatch);
}

void RemoteLibraryService::Disconnect() {
    this->wsc.Disconnect();
}
