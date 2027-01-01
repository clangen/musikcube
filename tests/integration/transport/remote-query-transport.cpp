#include <musikcore/api-impl/sdk/library-handles.h>
#include "../../support/PluginTestDispatcher.h"
#include "../../support/DispatchWorker.h"
#include "TestTransport.h"

#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/library/TrackListData.h>
#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/TrackMetadataQuery.h>
#include <atomic>
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>
#include <musikcore/library/query/ListPlaylistsQuery.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/SavePlaylistQuery.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/library/query/DeletePlaylistQuery.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/api-impl/plugin/PluginLibraryService.h>
#include <musikcore/musikcore.hpp>
#include <musikcore/net/WebSocketClient.h>
#include <musikcore/net/RemotePlaybackService.h>
#include <musikcore/runtime/ContextManagedServices.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/plugin/services.h>
#include "CoreRuntime.h"
#include "ApiHost.h"
#include "../../support/profile.hpp"
#include <musikcore/library/QueryRegistry.h>
#include <musikcore/db/Connection.h>
#include <sqlite/sqlite3.h>
#include <musikcore/db/Statement.h>
#include <musikcore/message-queue.hpp>
#include <musikcore/common/version.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/Common.h>
#include <musikcore/support/Messages.h>
#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <future>
#include <mutex>
#include <semaphore>
#include <thread>
#include <utility>
#include <algorithm>
#include <cstring>
#include <iostream>

#ifdef MUSIKCUBE_TEST_TUI_LIBRARIES
#include <musikcore/library/Indexer.h>
#include <musikcube/tui/app/util/LibraryConnections.h>
#include <shared/SettingKeys.h>
#endif

void TestFailNextAllocation();

namespace {
    /* Print the failed contract's source line while preserving the fixture's boolean assertion flow. */
    bool failure(int line) {
        std::fprintf(stderr, "Remote API contract failed at line %d\n", line);
        return false;
    }
    constexpr int64_t kPlaylistId = 7;
    constexpr int kAppendPlaylistOperation = 4;
    constexpr char kHeldSearch[] = "Held remote search";
    constexpr char kCapacitySearch[] = "Fill available requests";
    using musik::core::net::WebSocketClient;
    using musik::core::library::query::SearchTrackListQuery;
    using musik::core::library::query::TrackSortType;

    /* Owns its loopback listener and worker. Neither copyable nor movable. */
    class Server {
        public:
            using Json = nlohmann::json;
            using Reply = std::function<void(const Json&)>;
            using PlaybackScript = std::function<void(const Json&, Json, const Reply&, const Reply&)>;

            explicit Server(PlaybackScript script, std::function<bool()> accept = {})
            : Server(false, {}, {}, false, false, std::move(script), std::move(accept)) {}

            /* Bind a dynamic loopback port and select real typed-query forwarding or controlled mock replies. */
            explicit Server(bool library = false, musik::core::LibraryService::Shared local = {},
                std::string version = {}, bool closeAfterAuthentication = false, bool holdFirstProjection = false,
                PlaybackScript playbackScript = {}, std::function<bool()> accept = {},
                std::string uuid = "ae92681e-a95f-4884-a02b-877cbf62d357")
            {
                this->socket.clear_access_channels(websocketpp::log::alevel::all);
                this->socket.init_asio(&this->io);
                if (accept) {
                    this->socket.set_validate_handler([accept](auto) { return accept(); });
                }
                this->socket.set_http_handler([this](auto handle) {
                    auto connection = this->socket.get_con_from_hdl(handle);
                    if (connection->get_resource() == "/thumbnail/987654") {
                        connection->set_status(websocketpp::http::status_code::ok);
                        connection->set_body("remote artwork");
                    }
                    else if (connection->get_resource() == "/thumbnail/987657")
                    {
                        connection->set_status(websocketpp::http::status_code::ok);
                        connection->set_body("remote artwork");
                        connection->replace_header("Content-Length",
                            "15");
                        connection->replace_header("Connection", "close");
                    }
                    else if (connection->get_resource() == "/thumbnail/987655") {
                        connection->defer_http_response();
                        std::lock_guard lock(this->heldMutex);
                        this->httpHeld = true;
                        this->heldChanged.notify_all();
                    }
                    else {
                        connection->set_status(websocketpp::http::status_code::not_found);
                    }
                });
                this->socket.set_close_handler([this](auto) {
                    std::lock_guard<std::mutex> lock(this->heldMutex);
                    this->closed = true;
                    this->heldChanged.notify_all();
                });
                this->socket.set_message_handler([this, library, local, version = std::move(version), uuid = std::move(uuid),
                    closeAfterAuthentication, holdFirstProjection, playbackScript = std::move(playbackScript)](auto connection, auto message) {
                    const nlohmann::json request = nlohmann::json::parse(message->get_payload());
                    auto reply = nlohmann::json { { "id", request.at("id") }, { "name", request.at("name") }, { "type", "response" } };
                    if (request.at("name") == "authenticate") {
                        namespace close = websocketpp::close::status;
                        if (const auto code = this->loginClose.exchange(0)) {
                            this->socket.close(
                                connection, code, code == close::policy_violation ? "unauthenticated" : "");
                            return;
                        }
                        reply["options"]["authenticated"] = true;
                        if (!uuid.empty()) {
                            const auto database = local
                                ? std::static_pointer_cast<musik::core::library::LocalLibraryService>(local)->Uuid()
                                : uuid;
                            reply["options"]["environment"]["library_uuid"] = this->useTestUuid
                                ? "12345678-1234-4123-8123-123456789abc"
                                : database;
                        }
                        if (playbackScript) {
                            reply["options"]["environment"]["api_version"] = 23;
                            reply["options"]["environment"]["playlist_events"] = true;
                        }
                        reply["options"]["environment"]["app_version"] = version.empty()
                            ? std::to_string(MUSIKCUBE_VERSION_MAJOR) + "." +
                                std::to_string(MUSIKCUBE_VERSION_MINOR) + ".0"
                            : version;
                        /* a broadcast or a reply to another request cannot authenticate this session. */
                        if (version.size() >= 4 && version.compare(version.size() - 4, 4, ".999") == 0) {
                            auto unrelated = reply;
                            unrelated["options"]["environment"]["app_version"] = "invalid";
                            unrelated["type"] = "broadcast";
                            this->Send(connection, unrelated);
                            unrelated["type"] = "response";
                            unrelated["id"] = "another-request";
                            this->Send(connection, unrelated);
                        }
                        if (this->holdNextReply.exchange(false)) {
                            this->HoldReply(connection, reply);
                            return;
                        }
                        this->Send(connection, reply);
                        if (closeAfterAuthentication) {
                            this->socket.close(connection, websocketpp::close::status::normal, "Authentication completed");
                        }
                    }
                    else if (request.at("name") == "ping") {
                        this->Send(connection, reply);
                    }
                    else if (playbackScript) {
                        playbackScript(request, std::move(reply),
                            [&](const Json& frame) { this->Send(connection, frame); },
                            [&](const Json& frame) { this->HoldReply(connection, frame); });
                    }
                    else if (local) {
                        /* Forward real typed queries instead of inventing a second
                           library implementation; parity failures then isolate the
                           adapter/serialization boundary rather than SQL differences. */
                        const auto raw = request.at("options").at("raw_query_data").get<std::string>();
                        const auto query = nlohmann::json::parse(raw);
                        if (query.at("name") == musik::core::library::query::SetTrackRatingQuery::kQueryName) {
                            ++this->ratingRequests;
                        }
                        const auto command = musik::core::library::QueryRegistry::CreateLocalQueryFor(
                            raw, local);
                        if (!command || !local->EnqueueAndWait(command) ||
                            command->GetStatus() != musik::core::db::IQuery::Finished)
                        {
                            this->socket.close(connection, websocketpp::close::status::going_away, "Query failed");
                            return;
                        }
                        reply["options"]["raw_query_data"] = command->SerializeResult();
                        if (this->holdNextReply.exchange(false) ||
                            (query.at("name") == SearchTrackListQuery::kQueryName &&
                                query.at("options").at("filter") == kHeldSearch))
                        {
                            this->HoldReply(connection, reply);
                            return;
                        }
                        if (query.at("name") == "TrackMetadataQuery") {
                            auto expected = query.at("options").at("track").at("id").get<int64_t>();
                            if (this->heldMetadataId.compare_exchange_strong(expected, 0)) {
                                this->HoldReply(connection, reply);
                                return;
                            }
                        }
                        this->Send(connection, reply);
                    }
                    else if (library) {
                        /* Return projected pages for modern metadata reads, including
                        an absent second track so missing values remain observable. */
                        const auto query = nlohmann::json::parse(request.at("options").at("raw_query_data").get<std::string>());
                        if (query.at("name") == SearchTrackListQuery::kQueryName) {
                            reply["options"]["raw_query_data"] = R"({"result":{"headers":[0],"durations":{"0":10},"trackList":[42,17]}})";
                            if (query.at("options").at("filter") == "Invalid IDs") {
                                reply["options"]["raw_query_data"] = R"({"result":{"headers":[],"durations":{},"trackList":[0]}})";
                            }
                        }
                        else if (query.at("name") == musik::core::library::query::GetPlaylistQuery::kQueryName) {
                            reply["options"]["raw_query_data"] = R"({"result":{"headers":[],"trackList":[42,17,42]}})";
                        }
                        else if (query.at("name") == musik::core::library::query::CategoryTrackListQuery::kQueryName ||
                            query.at("name") == musik::core::library::query::DirectoryTrackListQuery::kQueryName)
                        {
                            reply["options"]["raw_query_data"] =
                                R"({"result":{"headers":[0,2],"durations":{"0":10,"2":4},"trackList":[42,17,42]}})";
                        }
                        else if (query.at("name") == musik::core::library::query::ListPlaylistsQuery::kQueryName) {
                            reply["options"]["raw_query_data"] = nlohmann::json {
                                { "result", { { { "id", kPlaylistId }, { "name", "Loopback Playlist" },
                                    { "source_id", nullptr }, { "kind", MC_PLAYLIST_MANUAL } } } }
                            }.dump();
                        }
                        else if (query.at("name") == musik::core::library::query::AllCategoriesQuery::kQueryName) {
                            reply["options"]["raw_query_data"] =
                                R"({"result":[{"id":0,"value":"album","type":"category"},{"id":0,"value":"genre","type":"category"}]})";
                        }
                        else if (query.at("name") == musik::core::library::query::SavePlaylistQuery::kQueryName) {
                            const auto& options = query.at("options");
                            const bool valid = options.at("op") == kAppendPlaylistOperation &&
                                options.at("playlistId") == kPlaylistId &&
                                options.at("tracks") == nlohmann::json::array({ 42, 17, 42 });
                            reply["options"]["raw_query_data"] = nlohmann::json {
                                { "result", valid }, { "playlistId", kPlaylistId }
                            }.dump();
                        }
                        else if (query.at("name") == musik::core::library::query::DeletePlaylistQuery::kQueryName) {
                            reply["options"]["raw_query_data"] = nlohmann::json {
                                { "result", query.at("options").at("playlistId") == kPlaylistId }
                            }.dump();
                        }
                        else if (query.at("name") == "TrackMetadataBatchQuery" &&
                            query.at("options").contains("fields") && !query.at("options").at("fields").empty())
                        {
                            const auto& options = query.at("options");
                            const auto& fields = options.at("fields");
                            auto rows = nlohmann::json::array();
                            bool hasTrack = false;
                            for (const auto& id : options.at("trackIds")) {
                                hasTrack |= id == 42;
                            }
                            if (hasTrack) {
                                auto values = nlohmann::json::array();
                                for (const auto& field : fields) {
                                    if (field == MC_TRACK_FIELD_TITLE) {
                                        values.push_back(nlohmann::json::array({ "Origin" }));
                                    }
                                    else if (field == MC_TRACK_FIELD_ID) {
                                        values.push_back(nlohmann::json::array({ "42" }));
                                    }
                                    else {
                                        values.push_back(nlohmann::json::array());
                                    }
                                }
                                rows.push_back({
                                    { "id", 42 },
                                    { "values", std::move(values) },
                                    { "replayGain", { { "trackGain", -7.5 }, { "albumPeak", 1.0 } } },
                                });
                            }
                            reply["options"]["raw_query_data"] = nlohmann::json {
                                { "projectedPage", { { "fields", fields }, { "rows", std::move(rows) } } }
                            }.dump();
                        }
                        else {
                            reply["options"]["raw_query_data"] =
                                R"({"result":{"42":{"id":42,"title":"Origin","replayGain":{}}}})";
                        }
                        if (query.at("name") == SearchTrackListQuery::kQueryName &&
                            query.at("options").at("filter") == kCapacitySearch)
                        {
                            this->HoldReply(connection, reply);
                            return;
                        }
                        const bool heldSearch = query.at("name") == SearchTrackListQuery::kQueryName &&
                            query.at("options").at("filter") == kHeldSearch;
                        if (holdFirstProjection) {
                            /* hold only the first metadata reply, so a second
                            remote read can prove the canceled slot is reusable. */
                            if (heldSearch) {
                                this->HoldReply(connection, reply);
                            }
                            else if (!this->heldProjection && query.at("name") == "TrackMetadataBatchQuery") {
                                this->heldProjection = true;
                                this->HoldReply(connection, reply);
                            }
                            else {
                                this->Send(connection, reply);
                            }
                            return;
                        }
                        if (++this->requests >= 3 || heldSearch) {
                            /* Keep replies pending until the test selects cancellation,
                               a reconnect, or shutdown; timing sleeps cannot establish
                               those races reliably. */
                            this->HoldReply(connection, reply);
                            return;
                        }
                        this->Send(connection, reply);
                    }
                    else if (++this->requests == 1) {
                        /* an album header outside the returned rows fails just this request, even on duplicate delivery. */
                        reply["options"]["success"] = true;
                        reply["options"]["raw_query_data"] = R"({"result":{"trackList":[42],"headers":[1]}})";
                        this->Send(connection, reply);
                        this->Send(connection, reply);
                    }
                    else {
                        /* Close while a second request has no reply. */
                        this->socket.close(connection, websocketpp::close::status::going_away, "");
                    }
                });
                this->socket.listen(asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), 0));
                asio::error_code error;
                this->port = this->socket.get_local_endpoint(error).port();
                if (error) {
                    throw std::runtime_error(error.message());
                }
                this->socket.start_accept();
                this->worker = std::thread([this] { this->socket.run(); });
            }

            /* Stop and join the listener worker before its socket and held-reply state are destroyed. */
            ~Server() {
                this->socket.stop();
                this->worker.join();
            }

            /* Expose the dynamically allocated listener port for isolated client settings. */
            unsigned short Port() const { return this->port; }

            mc_remote_session_options Endpoint() const {
                auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
                options.host = "127.0.0.1";
                options.websocket_port = this->port;
                return options;
            }

            void CloseNextLogin(websocketpp::close::status::value code) { this->loginClose = code; }

            void UseTestUuid(bool enabled) { this->useTestUuid = enabled; }

            unsigned RatingRequests() const { return this->ratingRequests; }

            void HoldNextReply() { this->holdNextReply = true; }

            bool WaitForArtworkRequest() {
                std::unique_lock lock(this->heldMutex);
                return this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this] { return this->httpHeld; });
            }

            void HoldMetadata(int64_t id) { this->heldMetadataId = id; }

            bool WaitForHeldReply(size_t minimum = 1) {
                std::unique_lock<std::mutex> lock(this->heldMutex);
                return this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this, minimum] {
                    return this->held && this->heldCount >= minimum;
                });
            }

            /* Wait for a withheld response, then send it or disconnect on the server's own event loop. */
            bool ReleaseHeld(bool disconnect) {
                std::unique_lock<std::mutex> lock(this->heldMutex);
                if (!this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this] { return bool(this->held); })) {
                    return false;
                }
                auto action = std::move(this->held);
                this->held = {};
                this->released = false;
                asio::post(this->io, [this, action, disconnect] {
                    action(disconnect);
                    std::lock_guard guard(this->heldMutex);
                    this->released = true;
                    this->heldChanged.notify_all();
                });
                return true;
            }

            /* wait until the held reply has been queued on the connection. */
            bool WaitForReleasedReply() {
                std::unique_lock lock(this->heldMutex);
                return this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this] { return this->released; });
            }

            /* wait for the peer's close handshake before checking that a later
            close event did not replace the original version-rejection reason. */
            bool WaitForClosed() {
                std::unique_lock<std::mutex> lock(this->heldMutex);
                return this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this] { return this->closed; });
            }

        private:
            void HoldReply(websocketpp::connection_hdl connection, const nlohmann::json& reply) {
                std::lock_guard<std::mutex> lock(this->heldMutex);
                ++this->heldCount;
                this->held = [this, connection, reply](bool disconnect) {
                    if (disconnect) {
                        this->socket.close(connection, websocketpp::close::status::going_away, "");
                    }
                    else {
                        websocketpp::lib::error_code error;
                        this->socket.send(connection, reply.dump(), websocketpp::frame::opcode::text, error);
                    }
                };
                this->heldChanged.notify_all();
            }

            /* Serialize one protocol response onto the accepted loopback websocket. */
            void Send(websocketpp::connection_hdl connection, const nlohmann::json& reply) {
                this->socket.send(connection, reply.dump(), websocketpp::frame::opcode::text);
            }

            asio::io_context io;
            websocketpp::server<websocketpp::config::asio> socket;
            std::thread worker;
            unsigned short port = 0;
            unsigned requests = 0;
            std::mutex heldMutex;
            std::condition_variable heldChanged;
            std::function<void(bool)> held;
            size_t heldCount = 0;
            bool closed = false;
            bool heldProjection = false;
            bool httpHeld = false;
            bool released = false;
            std::atomic<bool> useTestUuid { false };
            std::atomic<websocketpp::close::status::value> loginClose { 0 };
            std::atomic<unsigned> ratingRequests { 0 };
            std::atomic<bool> holdNextReply { false };
            std::atomic<int64_t> heldMetadataId { 0 };
    };

    /* Owns observations shared by the test and client threads. Neither copyable nor movable. */
    class Listener final : public WebSocketClient::Listener {
        public:
            void OnClientMessage(const nlohmann::json& message) override {
                std::lock_guard lock(this->mutex);
                this->messages.push_back(message.at("name").get<std::string>());
            }

            /* Publish connection readiness under the listener mutex and wake deadline-based observers. */
            void OnClientStateChanged(Client*, State state, State) override {
                std::lock_guard<std::mutex> lock(this->mutex);
                this->connected = state == State::Connected;
                this->changed.notify_all();
            }
            void QueryFinished(const std::string& name, QueryError error) {
                std::lock_guard lock(this->mutex);
                if (error == QueryError::None) {
                    ++this->successes;
                }
                else {
                    this->failures.emplace_back(name, error);
                }
                this->changed.notify_all();
            }

            /* Wait until authentication completes instead of relying on socket-startup timing. */
            bool WaitForConnection() {
                std::unique_lock<std::mutex> lock(this->mutex);
                return this->changed.wait_for(lock, std::chrono::seconds(5), [this] { return this->connected; });
            }

            /* Wait for the expected failures, but stop early on an unexpected success. */
            bool WaitForFailures(size_t count) {
                std::unique_lock<std::mutex> lock(this->mutex);
                return this->changed.wait_for(lock, std::chrono::seconds(5),
                    [this, count] { return this->failures.size() >= count || this->successes; });
            }

            /* Verify one parse failure followed by one disconnect failure, with no successful or duplicate
               delivery. */
            bool Matches(const std::string& malformed, const std::string& unanswered) const {
                std::lock_guard<std::mutex> lock(this->mutex);
                return this->messages == std::vector<std::string> { "authenticate", "send_raw_query", "send_raw_query" } &&
                    !this->successes && this->failures == decltype(this->failures) { { malformed, QueryError::ParseFailed }, { unanswered, QueryError::Disconnected } };
            }

        private:
            mutable std::mutex mutex;
            std::condition_variable changed;
            bool connected = false;
            std::vector<std::string> messages;
            unsigned successes = 0;
            std::vector<std::pair<std::string, QueryError>> failures;
    };
    bool checkSocketWorker() {
        using namespace std::chrono_literals;
        int attempts = 0;
        Server server(true, {}, {}, false, false, {}, [&] { return ++attempts > 1; });
        Listener listener;
        WebSocketClient client(listener, true, 1);
        client.Connect("127.0.0.1", server.Port(), "", false);
        /* The first handshake fails. No application event loop runs here. */
        if (!listener.WaitForConnection()) {
            return failure(__LINE__);
        }

        const auto version = client.ConnectionVersion();
        std::promise<void> blocked, release;
        auto gate = release.get_future().share();
        const auto pause = [&] {
            blocked.set_value();
            gate.wait();
            return nullptr;
        };
        if (client.SendRequest("ping", "pause", version, 256, pause) != MC_OK) {
            return failure(__LINE__);
        }
        blocked.get_future().wait();

        auto cancelledQuery = std::make_shared<SearchTrackListQuery>(
            SearchTrackListQuery::MatchType::Substring, kCapacitySearch, TrackSortType::Album);
        bool released = true;
        for (int i = 0; i < 128 && released; ++i) {
            auto result = std::make_shared<bool>(false);
            std::weak_ptr<bool> retained = result;
            released = client.EnqueueQuery(cancelledQuery, version,
                [result = std::move(result)](auto) { *result = true; }) == MC_OK;
            client.DiscardQuery(cancelledQuery);
            released = released && retained.expired();
        }
        /* Cancelled reads released their callbacks. While the socket is paused,
           the send budget still has room for only one of these large requests. */
        const auto ping = [] { return nlohmann::json(nullptr); };
        const auto first = client.SendRequest("ping", "first", version, 3 * 1024 * 1024, ping);
        const auto second = client.SendRequest("ping", "second", version, 3 * 1024 * 1024, ping);
        std::promise<WebSocketClient::QueryError> completed;
        auto reply = completed.get_future();
        /* The fixture holds replies for cancelled searches. This separate
           search must still receive its own reply on the same connection. */
        auto query = std::make_shared<SearchTrackListQuery>(
            SearchTrackListQuery::MatchType::Substring, "", TrackSortType::Album);
        const auto accepted = client.EnqueueQuery(query, version, [&](auto status) { completed.set_value(status); });
        release.set_value();
        const bool read = accepted == MC_OK && reply.wait_for(5s) == std::future_status::ready &&
            reply.get() == WebSocketClient::QueryError::None;
        client.Disconnect();
        return released && read && first == MC_OK && second == MC_ERROR_QUEUE_FULL;
    }

    bool checkTranscoderOptions() {
        mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "127.0.0.1";
        if (options.transcode_mode != MC_REMOTE_TRANSCODE_ORIGINAL || options.transcoder_bitrate_kbps ||
            options.transcoder_format != MC_REMOTE_TRANSCODER_MP3)
        {
            return failure(__LINE__);
        }

        mc_remote_session* session = nullptr;
        options.transcode_mode = static_cast<mc_remote_transcode_mode>(UINT32_MAX);
        if (mc_remote_session_create(&options, &session) != MC_ERROR_INVALID_ARGUMENT || session) {
            return failure(__LINE__);
        }
        options.transcode_mode = MC_REMOTE_TRANSCODE_ALWAYS;
        options.transcoder_bitrate_kbps = 9999;
        if (mc_remote_session_create(&options, &session) != MC_ERROR_INVALID_ARGUMENT || session) {
            return failure(__LINE__);
        }
        options.transcoder_bitrate_kbps = 128;
        options.transcoder_format = static_cast<mc_remote_transcoder_format>(UINT32_MAX);
        if (mc_remote_session_create(&options, &session) != MC_ERROR_INVALID_ARGUMENT || session) {
            return failure(__LINE__);
        }

        /* an older caller has no transcoding fields. ignore everything past its declared size. */
        options.struct_size = offsetof(mc_remote_session_options, transcode_mode);
        if (mc_remote_session_create(&options, &session) != MC_OK || !session) {
            return failure(__LINE__);
        }
        mc_remote_session_destroy(&session);
        return true;
    }

    bool connectSession(musik::core::api::Context& context, musik::core::api::RemoteSession& session) {
        bool connected = false;
        const auto request = session.Connect(context, [&](mc_result result, mc_remote_state state, std::string_view) {
            connected = result == MC_OK && state == MC_REMOTE_CONNECTED;
        });
        return context.Wait(request) == MC_OK && connected && session.State() == MC_REMOTE_CONNECTED;
    }

    /* hold real socket replies across selection, reconnect and teardown.
    unfinished requests settle once and retained results remain usable. */
    bool checkRemoteAbi() {
        if (!checkTranscoderOptions()) {
            return failure(__LINE__);
        }

        using namespace musik::core;
        using namespace musik::core::api;

        Server server(true);
        const auto settings = musik::core::Settings::ForComponent(prefs::components::Settings);
        settings->SetBool(prefs::keys::SaveSessionOnExit, false);
        struct SelectionNotice {
            Context* context = nullptr;
            bool local = false;
        } notice;
        std::vector<mc_indexer_event_type> indexEvents;
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_ALL;
        Context context(options);
        notice.context = &context;
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };

        RemoteSession session(server.Endpoint());
        if (!connectSession(context, session)) {
            return failure(__LINE__);
        }
        const auto selected = session.OpenLibrary();
        context.SetLibrary(selected);
        if (!context.GetLibrary() || !context.GetLibrary()->SameLibrary(selected) ||
            context.GetLibraryStatus().kind != MC_LIBRARY_REMOTE ||
            context.GetLibraryStatus().state != MC_LIBRARY_CONNECTED ||
            context.GetLibraryStatus().endpoint.empty())
        {
            return failure(__LINE__);
        }

        /* a remote selection leaves the default local indexer available. */
        auto localLibrary = context.GetDefaultLocalLibrary();
        const auto originalPaths = localLibrary.IndexerPaths(context);
        const auto directory = sdk::fs::pathFromUtf8(GetDataDirectory()) / "indexer-contract-path";
        std::filesystem::create_directories(directory);
        const auto testPath = sdk::fs::pathToUtf8(directory);
        auto indexListener = localLibrary.RegisterIndexerListener(context, [&](const mc_indexer_event& notification) {
            indexEvents.push_back(notification.type);
        });
        /* a path change schedules a scan. wait for our own request to finish
        before making another edit that would need the same database lock. */
        const auto scanLocal = [&] {
            indexEvents.clear();
            mc_result outcome = MC_ERROR_INTERNAL;
            const auto scan = localLibrary.ScheduleScan(context, MC_INDEXER_SCAN_ALL,
                [&](mc_result result, std::string_view) { outcome = result; });
            if (context.Wait(scan) != MC_OK || outcome != MC_OK ||
                context.GetLibraryStatus().kind != MC_LIBRARY_REMOTE)
            {
                return false;
            }
            const auto started = std::find(indexEvents.begin(), indexEvents.end(), MC_INDEXER_STARTED);
            return started != indexEvents.end() &&
                std::find(started, indexEvents.end(), MC_INDEXER_FINISHED) != indexEvents.end();
        };
        if (localLibrary.AddIndexerPath(context, testPath) != MC_OK || !scanLocal()) {
            return failure(__LINE__);
        }
        const auto addedPaths = localLibrary.IndexerPaths(context);
        if (std::find(addedPaths.begin(), addedPaths.end(), NormalizeDir(testPath)) == addedPaths.end() ||
            localLibrary.RemoveIndexerPath(context, testPath) != MC_OK || !scanLocal() ||
            localLibrary.IndexerPaths(context) != originalPaths)
        {
            return failure(__LINE__);
        }

        indexListener.UnregisterListener();
        auto selectionListener = context.RegisterLibraryListener([&notice](const mc_library_event& notification) {
            if (notification.type == MC_LIBRARY_CHANGED && notification.payload.selection_changed &&
                notice.context->GetLibraryStatus().kind == MC_LIBRARY_LOCAL)
            {
                notice.local = notice.context->GetLibrary().has_value();
            }
        });
        if (mc_context_set_library(context.Get(), nullptr) != MC_ERROR_UNSUPPORTED) {
            return failure(__LINE__);
        }

        TrackList tracks;
        TrackPage page;
        unsigned calls = 0;
        mc_result status = MC_ERROR_INTERNAL;
        auto playback = context.GetPlayback();
        const auto queueSize = [&] {
            const auto queue = playback.Queue();
            return queue ? queue->Size() : SIZE_MAX;
        };
        const auto queueId = [&](size_t row) {
            const auto queue = playback.Queue();
            size_t count = 0;
            const auto* ids = queue ? queue->Ids(count) : nullptr;
            return ids && row < count ? ids[row] : int64_t {};
        };
        const auto dispatch = [&](unsigned expected) {
            return wait([&] { return context.Dispatch() == MC_OK && calls == expected; });
        };

        context.OpenTrackSearch(TrackSearch { { "Origin" } }, [&](mc_result result, TrackList found, std::string_view) {
                status = result;
                tracks = std::move(found);
                ++calls;
            });
        if (!dispatch(1) || status != MC_OK || tracks.Size() != 2 || tracks.Id(0) != 42 ||
            tracks.Id(1) != 17 || !tracks.StartsAlbum(0) || tracks.AlbumDurationSeconds(0) != 10)
        {
            return failure(__LINE__);
        }

        const TrackRange range { 0, 2, { MC_TRACK_FIELD_TITLE } };
        const auto receive = [&](mc_result result, TrackPage found, std::string_view error) {
            status = (result == MC_OK) == error.empty() ? result : MC_ERROR_INTERNAL;
            page = std::move(found);
            ++calls;
        };
        tracks.Read(context, range, receive);
        if (!dispatch(2) || status != MC_OK || page.Size() != 2 || page.Track(0).Title() != "Origin" ||
            !page.Track(0).ReplayGain() || page.Track(0).ReplayGain()->track_gain.value != -7.5f || page.Track(0).ReplayGain()->album_peak.present ||
            page.Id(1) != 17 || page.Track(1).Value(MC_TRACK_FIELD_TITLE).data() || page.Track(1).ReplayGain())
        {
            return failure(__LINE__);
        }

        const auto reference = tracks.Ref(0);
        if (playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
            queueSize() != 1)
        {
            return failure(__LINE__);
        }

        /* Search rows and playback must share the selected backend. */
        if (playback.ReplaceQueue(tracks) != MC_OK || queueSize() != tracks.Size()) {
            return failure(__LINE__);
        }
        if (playback.HotSwapQueue(tracks, 0) != MC_OK || queueSize() != tracks.Size()) {
            return failure(__LINE__);
        }
        if (playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            return failure(__LINE__);
        }
        const auto queue = context.GetPlayback().Queue();
        size_t queued = 0;
        const auto ids = queue ? queue->Ids(queued) : nullptr;
        if (!ids || queued != tracks.Size() * 2 ||
            !std::equal(ids, ids + tracks.Size(), ids + tracks.Size()))
        {
            return failure(__LINE__);
        }

        /* Switch before releasing a cancelled remote read. The next remote request still uses the original library. */
        const auto pending = tracks.Read(context, range, receive);
        context.SetLibrary(localLibrary);
        if (notice.local || context.Dispatch() != MC_OK || !notice.local) {
            return failure(__LINE__);
        }
        if (!playback.Queue()->SameEntries(*queue) || playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
            queueSize() != queued + 1)
        {
            return failure(__LINE__);
        }
        if (context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL || !context.GetLibrary()) {
            return failure(__LINE__);
        }
        context.QueryTracks(TrackQuery { { "" } }, receive);
        if (!dispatch(3) || status != MC_OK) {
            std::fprintf(stderr, "Local handoff: status=%d calls=%u\n", status, calls);
            return failure(__LINE__);
        }

        if (context.Cancel(pending) != MC_OK || !dispatch(4) || status != MC_ERROR_CANCELLED ||
            !server.ReleaseHeld(false))
        {
            return failure(__LINE__);
        }
        reference.Read(context, { MC_TRACK_FIELD_TITLE }, receive);
        if (!server.ReleaseHeld(true) || !dispatch(5) || status != MC_ERROR_IO) {
            return failure(__LINE__);
        }

        /* the interrupted read failed, but the same database can still serve the queue and reference. */
        if (!connectSession(context, session)) {
            return failure(__LINE__);
        }
        context.SetLibrary(selected);
        auto reconnected = context.GetLibrary();
        if (!reconnected || !reconnected->SameLibrary(selected) ||
            queueSize() != queued + 1 || queueId(0) != reference.Id() ||
            playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) != MC_OK)
        {
            return failure(__LINE__);
        }
        reference.Read(context, { MC_TRACK_FIELD_TITLE }, receive);
        if (!server.ReleaseHeld(false) || !dispatch(6) || status != MC_OK || page.Track(0).Title() != "Origin") {
            return failure(__LINE__);
        }

        reconnected->OpenPlaylist(context, 1,
            [&](mc_result result, TrackList found, std::string_view) {
                status = result;
                tracks = std::move(found);
                ++calls;
            });
        if (!server.ReleaseHeld(false) || !dispatch(7) || status != MC_OK || tracks.Size() != 3 ||
            tracks.Id(0) != 42 || tracks.Id(1) != 17 || tracks.Id(2) != 42 ||
            tracks.AlbumDurationSeconds(0) != 0 ||
            playback.ReplaceQueue(tracks) != MC_OK ||
            queueSize() != 3 || queueId(2) != 42)
        {
            return failure(__LINE__);
        }
        if (playback.ClearQueue() != MC_OK) {
            return failure(__LINE__);
        }

        /* old and new references can edit the same queue. */
        const auto current = tracks.Ref(0);
        if (current.Id() != reference.Id() ||
            playback.UseTrack(current, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
            playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
            queueSize() != 2 || queueId(0) != current.Id() || queueId(1) != current.Id())
        {
            return failure(__LINE__);
        }

        // A 4.0 server needs no feature-specific handshake to run selections.
        constexpr auto selectionFlags = MC_LIBRARY_CAPABILITY_TRACK_PREDICATES | MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS;
        if ((reconnected->GetStatus().capabilities & selectionFlags) != selectionFlags) {
            return failure(__LINE__);
        }

        /* an older server offers playlist queries without notifications. */
        mc_subscription* unavailable = nullptr;
        if ((reconnected->GetStatus().capabilities & MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS) ||
            mc_playlist_register_listener(context.Get(), reconnected->Get(), [](void*, const mc_playlist_event*) {},
                nullptr, &unavailable) != MC_ERROR_UNSUPPORTED || unavailable)
        {
            return failure(__LINE__);
        }

        bool listed = false;
        reconnected->ListPlaylists(context, [&](mc_result result, auto playlists, std::string_view) {
            listed = result == MC_OK && playlists.size() == 1 &&
                playlists.front().id == kPlaylistId && playlists.front().name == "Loopback Playlist" &&
                playlists.front().kind == MC_PLAYLIST_MANUAL;
            ++calls;
        });
        if (!server.ReleaseHeld(false) || !dispatch(8) || !listed) {
            return failure(__LINE__);
        }
        const auto written = [&](mc_result result, int64_t id, std::string_view) {
            status = id == kPlaylistId ? result : MC_ERROR_NOT_FOUND;
            ++calls;
        };
        reconnected->AppendPlaylistByIds(context, kPlaylistId, { 42, 17, 42 }, written);
        if (!server.ReleaseHeld(false) || !dispatch(9) || status != MC_OK) {
            return failure(__LINE__);
        }
        reconnected->DeletePlaylist(context, kPlaylistId, written);
        if (!server.ReleaseHeld(false) || !dispatch(10) || status != MC_OK) {
            return failure(__LINE__);
        }

        const auto receiveSelection = [&](mc_result result, TrackList selection, std::string_view) {
            status = result;
            tracks = std::move(selection);
            ++calls;
        };
        reconnected->OpenCategory(context, MC_TRACK_FIELD_ALBUM, 1, MC_TRACK_SEARCH_ALBUM, receiveSelection);
        if (!server.ReleaseHeld(false) || !dispatch(11) || status != MC_OK || tracks.Size() != 3 ||
            !tracks.StartsAlbum(2) || tracks.AlbumDurationSeconds(2) != 4)
        {
            return failure(__LINE__);
        }
        const auto album = std::move(tracks);
        reconnected->OpenDirectory(context, "/remote/music", receiveSelection);
        if (!server.ReleaseHeld(false) || !dispatch(12) || status != MC_OK || tracks.Size() != 3 ||
            tracks.Id(0) != 42 || tracks.Id(1) != 17 || tracks.Id(2) != 42 || !tracks.StartsAlbum(0))
        {
            return failure(__LINE__);
        }

        reconnected->OpenTrackSearch(context, TrackSearch { { "Invalid IDs" } }, receiveSelection);
        if (!server.ReleaseHeld(false) || !dispatch(13) || status != MC_ERROR_IO || tracks) {
            return failure(__LINE__);
        }

        /* only the unfinished album request fails on disconnect. */
        reconnected->SelectSources({ 12 });
        reconnected->OpenCategory(context, MC_TRACK_FIELD_ALBUM, 1, MC_TRACK_SEARCH_ALBUM, receiveSelection);
        if (!server.WaitForHeldReply()) {
            return failure(__LINE__);
        }
        /* an offline handle cannot replace the local selection. the same
        view must keep its source filter after authenticating again. */
        const auto connectionVersion = reconnected->Get()->instance->ConnectionVersion();
        context.SetLibrary(localLibrary);
        if (session.Disconnect() != MC_OK ||
            mc_context_set_library(context.Get(), reconnected->Get()) != MC_ERROR_NOT_FOUND ||
            context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL || !connectSession(context, session))
        {
            return failure(__LINE__);
        }
        context.SetLibrary(*reconnected);
        reconnected = context.GetLibrary();
        if (!reconnected || reconnected->Get()->instance->ConnectionVersion() == connectionVersion ||
            !server.ReleaseHeld(false) || !dispatch(14) || status != MC_ERROR_IO || tracks)
        {
            return failure(__LINE__);
        }
        const auto restoredScope = reconnected->GetScope();
        if (!restoredScope.Get()->sources || restoredScope.Get()->sources->count != 1 ||
            restoredScope.Get()->sources->ids[0] != 12)
        {
            return failure(__LINE__);
        }
        reconnected->ClearScope();
        const auto preservedSize = queueSize();
        if (preservedSize != 2 || playback.InsertResult(album, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
            queueSize() != preservedSize + album.Size())
        {
            return failure(__LINE__);
        }

        std::vector<std::string> fields;
        context.ListCategoryFields([&](mc_result result, std::vector<std::string> values, std::string_view) {
            if (result == MC_OK) {
                fields = std::move(values);
            }
        });
        if (!server.ReleaseHeld(false) || !wait([&] { return context.Dispatch() == MC_OK && !fields.empty(); }) ||
            fields != std::vector<std::string> { MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_GENRE })
        {
            return failure(__LINE__);
        }

        /* keep one live read through shutdown. cancelled requests must release
        transport slots even while the server withholds every reply. */
        constexpr unsigned cancelledQueries = 64;
        for (unsigned i = 0; i <= cancelledQueries; ++i) {
            const auto request = reconnected->OpenTrackSearch(context, TrackSearch { { "Origin" } },
                [&](mc_result result, TrackList, std::string_view) {
                    status = result;
                    ++calls;
                });
            if (i == 0) {
                continue;
            }
            const auto before = calls;
            if (context.Cancel(request) != MC_OK || !dispatch(before + 1) || status != MC_ERROR_CANCELLED) {
                return failure(__LINE__);
            }
        }
        const auto before = calls;
        if (context.Shutdown() != MC_OK || calls != before + 1 || status != MC_ERROR_CANCELLED ||
            !server.ReleaseHeld(true))
        {
            return failure(__LINE__);
        }
        const auto settled = calls;
        return context.Dispatch() == MC_OK && calls == settled;
    }
    /* counts mutation broadcasts so rejected writes cannot announce success. */
    class PlaylistEvents final : public musik::core::runtime::IMessageTarget {
    public:
        void ProcessMessage(musik::core::runtime::IMessage& input) override {
            using namespace musik::core;
            if (input.Type() == message::PlaylistCreated || input.Type() == message::PlaylistModified ||
                input.Type() == message::PlaylistRenamed || input.Type() == message::PlaylistDeleted)
            {
                ++this->count;
            }
        }

        unsigned count = 0;
    };

    bool checkScopeAcceptance(musik::core::api::Context& context, CoreRuntime& host,
        const musik::core::api::Library& local, const musik::core::api::Library& remote, const char* database)
    {
        using namespace musik::core;
        using namespace musik::core::api;
        constexpr int64_t fileId = 900001, providerId = 900002, hiddenId = 900003;
        const auto events = std::make_shared<PlaylistEvents>();
        host.Queue().RegisterForBroadcasts(events);
        db::Connection fixture;
        if (fixture.Open(database) != db::Okay ||
            fixture.Execute(
                "INSERT INTO tracks(id,title,source_id,external_id,visible,album_id,visual_artist_id,"
                "visual_genre_id,album_artist_id,path_id,directory_id,duration,track) "
                "SELECT 900001,'Scope acceptance Files',0,'scope-files',1,album_id,visual_artist_id,"
                "visual_genre_id,album_artist_id,path_id,directory_id,12,1 FROM tracks WHERE visible=1 LIMIT 1") !=
                db::Okay ||
            fixture.Execute(
                "INSERT INTO tracks(id,title,source_id,external_id,visible,album_id,visual_artist_id,"
                "visual_genre_id,album_artist_id,path_id,directory_id,duration,track) "
                "SELECT 900002,'Scope acceptance Provider',7,'scope-provider',1,album_id,visual_artist_id,"
                "visual_genre_id,album_artist_id,path_id,directory_id,18,2 FROM tracks WHERE id=900001") != db::Okay ||
            fixture.Execute("INSERT INTO tracks(id,title,source_id,external_id,visible) "
                            "VALUES(900003,'Scope acceptance Hidden',7,'scope-hidden',0)") != db::Okay)
        {
            return failure(__LINE__);
        }
        for (const auto* library : { &local, &remote }) {
            context.SetLibrary(*library);
            mc_library* raw = nullptr;
            if (mc_context_get_library(context.Get(), &raw) != MC_OK) {
                return failure(__LINE__);
            }
            Library selected(raw);
            const auto await = [&](auto predicate) {
                const bool completed = host.Await([&] {
                    return context.Dispatch() == MC_OK && predicate();
                });
                if (!completed) {
                    /* accepted callbacks borrow this function's stack. stop
                    before unwinding can leave those callbacks dangling. */
                    std::fputs("scope acceptance dispatcher failed\n", stderr);
                    std::abort();
                }
                return completed;
            };
            mc_result status = MC_ERROR_INTERNAL;
            bool done = false;
            TrackList retained;
            selected.OpenTrackSearch(context, { "Scope acceptance" }, [&](mc_result result, TrackList tracks, std::string_view) {
                    status = result;
                    retained = std::move(tracks);
                    done = true;
                });
            if (!await([&] {
                    return done;
                }) ||
                status != MC_OK || retained.Size() != 2 || retained.Id(0) != fileId || retained.Id(1) != providerId ||
                !retained.StartsAlbum(0) || retained.StartsAlbum(1) || retained.AlbumDurationSeconds(0) != 30)
            {
                return failure(__LINE__);
            }
            for (const int32_t source : { 0, 7 }) {
                selected.SelectSources({ source });
                done = false;
                TrackList filtered;
                selected.OpenTrackSearch(context, { "Scope acceptance" },
                    [&](mc_result result, TrackList rows, std::string_view) {
                        status = result;
                        filtered = std::move(rows);
                        done = true;
                    });
                if (!await([&] {
                        return done;
                    }) ||
                    status != MC_OK || filtered.Size() != 1 || filtered.Id(0) != (source == 0 ? fileId : providerId) ||
                    filtered.AlbumDurationSeconds(0) != (source == 0 ? 12 : 18))
                {
                    return failure(__LINE__);
                }
                struct Categories {
                    bool done = false;
                    mc_result status = MC_ERROR_INTERNAL;
                    size_t count = 0;
                } categories;
                mc_request_id request = 0;
                const auto receiveCategories = [](mc_result result, const mc_category_page* page, const mc_error*,
                                                   void* data) {
                    auto& categories = *static_cast<Categories*>(data);
                    categories = { true, result, page ? page->count : 0 };
                };
                for (const char* field : { "genre", "artist", "album" }) {
                    categories = {};
                    auto query = mc_related_categories_query MC_RELATED_CATEGORIES_QUERY_DEFAULT;
                    query.field = field;
                    query.filter.track_filter = "Scope acceptance";
                    if (mc_library_get_related_categories_async(
                            context.Get(), selected.Get(), &query, receiveCategories, &categories, &request) != MC_OK ||
                        !await([&] {
                            return categories.done;
                        }) ||
                        categories.status != MC_OK || categories.count != 1)
                    {
                        return failure(__LINE__);
                    }
                }
                if (source == 7) {
                    categories = {};
                    if (mc_library_list_albums_async(
                            context.Get(), selected.Get(), "",
                            [](mc_result result, const mc_album_entry*, size_t count, const mc_error*, void* data) {
                                auto& categories = *static_cast<Categories*>(data);
                                categories = { true, result, count };
                            },
                            &categories, &request) != MC_OK ||
                        !await([&] {
                            return categories.done;
                        }) ||
                        categories.status != MC_OK || categories.count != 1)
                    {
                        return failure(__LINE__);
                    }
                }
            }
            selected.SelectSources({});
            done = false;
            TrackPage page;
            retained.Read(context, { 1, 1, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_SOURCE_ID } },
                [&](mc_result result, TrackPage rows, std::string_view) {
                    status = result;
                    page = std::move(rows);
                    done = true;
                });
            if (!await([&] {
                    return done;
                }) ||
                status != MC_OK || page.Size() != 1 || page.Id(0) != providerId ||
                page.Value(0, 0) != "Scope acceptance Provider" || page.Value(0, 1) != "7")
            {
                return failure(__LINE__);
            }
            auto retainedRef = retained.Ref(0);
            retained = TrackList();
            done = false;
            retainedRef.Read(context, { MC_TRACK_FIELD_TITLE },
                [&](mc_result result, TrackPage rows, std::string_view) {
                    status = result;
                    page = std::move(rows);
                    done = true;
                });
            if (!await([&] {
                    return done;
                }) ||
                status != MC_OK || page.Size() != 1 || page.Id(0) != fileId ||
                page.Value(0, 0) != "Scope acceptance Files")
            {
                return failure(__LINE__);
            }
            done = false;
            retainedRef.SetRating(context, 3, [&](mc_result result, std::string_view) {
                status = result;
                done = true;
            });
            if (!await([&] {
                    return done;
                }) ||
                status != MC_OK)
            {
                return failure(__LINE__);
            }
            const int64_t directIds[] { hiddenId, fileId, INT64_MAX, fileId };
            auto direct = selected.MakeTrackList(directIds, 4);
            done = false;
            direct.Read(context, { 0, 4, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_RATING } },
                [&](mc_result result, TrackPage rows, std::string_view) {
                    status = result;
                    page = std::move(rows);
                    done = true;
                });
            if (!await([&] {
                    return done;
                }) ||
                status != MC_OK || page.Size() != 4 || page.Id(0) != hiddenId || page.Id(2) != INT64_MAX ||
                page.Value(2, 0).data() || page.Value(1, 1) != "3" || page.Id(3) != fileId)
            {
                return failure(__LINE__);
            }

            struct Write {
                bool done = false;
                mc_result status = MC_ERROR_INTERNAL;
                int64_t id = 0;
            } write;
            const auto receiveWrite = [](mc_result status, int64_t id, const mc_error*, void* data) {
                auto& write = *static_cast<Write*>(data);
                write = { true, status, id };
            };
            mc_request_id request = 0;
            const auto writeMatches = [&](mc_result expected) {
                return await([&] {
                    return write.done;
                }) &&
                    write.status == expected && (expected == MC_OK ? write.id > 0 : write.id == 0);
            };
            const auto contents = [&](int64_t id, const std::vector<int64_t>& expected) {
                done = false;
                TrackList tracks;
                selected.OpenPlaylist(context, id, [&](mc_result result, TrackList rows, std::string_view) {
                    status = result;
                    tracks = std::move(rows);
                    done = true;
                });
                if (!await([&] {
                        return done;
                    }) ||
                    status != MC_OK || tracks.Size() != expected.size())
                {
                    return false;
                }
                std::set<int64_t> entryIds;
                for (size_t i = 0; i < expected.size(); ++i) {
                    const auto entry = tracks.PlaylistTrackId(i);
                    if (tracks.Id(i) != expected[i] || entry <= 0 || !entryIds.insert(entry).second) {
                        return false;
                    }
                }
                return tracks.PlaylistTrackId(expected.size()) == 0;
            };
            /* the same missing identities must fail locally and over the wire. */
            host.Dispatch();
            const auto beforeMissing = events->count;
            if (mc_library_delete_playlist_async(
                    context.Get(), selected.Get(), INT64_MAX, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_ERROR_NOT_FOUND))
            {
                return failure(__LINE__);
            }
            host.Dispatch();
            if (events->count != beforeMissing) {
                return failure(__LINE__);
            }
            done = false;
            direct.Ref(2).SetRating(context, 3, [&](mc_result result, std::string_view) {
                status = result;
                done = true;
            });
            if (!await([&] { return done; }) || status != MC_ERROR_NOT_FOUND) {
                return failure(__LINE__);
            }
            write = {};
            auto create = mc_playlist_create_options MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
            create.name = "Scope acceptance playlist";
            const int64_t mixed[] { fileId, providerId, fileId };
            if (mc_library_create_playlist_async(
                    context.Get(), selected.Get(), &create, mixed, 3, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_OK))
            {
                return failure(__LINE__);
            }
            const auto globalId = write.id;
            if (!contents(globalId, { fileId, providerId, fileId })) {
                return failure(__LINE__);
            }
            const auto entryIds = [&](std::vector<int64_t>& ids) {
                done = false;
                TrackList tracks;
                selected.OpenPlaylist(context, globalId, [&](mc_result result, TrackList rows, std::string_view) {
                    status = result;
                    tracks = std::move(rows);
                    done = true;
                });
                if (!await([&] { return done; }) || status != MC_OK) return false;
                ids.clear();
                for (size_t i = 0; i < tracks.Size(); ++i) ids.push_back(tracks.PlaylistTrackId(i));
                return true;
            };
            std::vector<int64_t> initialIds, movedIds, remainingIds;
            if (!entryIds(initialIds) || initialIds.size() != 3) return failure(__LINE__);
            const size_t movedRows[] { 0, 2 };
            write = {};
            if (mc_library_move_playlist_rows_async(context.Get(), selected.Get(), globalId,
                    movedRows, 2, 3, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_OK) || !contents(globalId, { providerId, fileId, fileId })) {
                return failure(__LINE__);
            }
            if (!entryIds(movedIds) || movedIds != std::vector<int64_t> { initialIds[1], initialIds[0], initialIds[2] }) {
                return failure(__LINE__);
            }
            const size_t removedRows[] { 0, 2 };
            write = {};
            if (mc_library_remove_playlist_rows_async(context.Get(), selected.Get(), globalId,
                    removedRows, 2, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_OK) || !contents(globalId, { fileId })) {
                return failure(__LINE__);
            }
            if (!entryIds(remainingIds) || remainingIds != std::vector<int64_t> { initialIds[0] }) {
                return failure(__LINE__);
            }
            const size_t invalidRows[] { 0, 0 };
            write = {};
            if (mc_library_remove_playlist_rows_async(context.Get(), selected.Get(), globalId,
                    invalidRows, 2, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_ERROR_INVALID_ARGUMENT) || !contents(globalId, { fileId })) {
                return failure(__LINE__);
            }
            const size_t oneRow[] { 0 };
            write = {};
            if (mc_library_move_playlist_rows_async(context.Get(), selected.Get(), globalId,
                    oneRow, 1, 2, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_ERROR_INVALID_ARGUMENT) || !contents(globalId, { fileId })) {
                return failure(__LINE__);
            }
            const size_t missingRow[] { 1 };
            write = {};
            if (mc_library_remove_playlist_rows_async(context.Get(), selected.Get(), globalId,
                    missingRow, 1, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_ERROR_INVALID_ARGUMENT) || !contents(globalId, { fileId })) {
                return failure(__LINE__);
            }
            if (!entryIds(remainingIds) || remainingIds != std::vector<int64_t> { initialIds[0] }) {
                return failure(__LINE__);
            }
            write = {};
            if (mc_library_save_playlist_async(context.Get(), selected.Get(), globalId, "",
                    mixed, 3, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_OK) || !contents(globalId, { fileId, providerId, fileId })) {
                return failure(__LINE__);
            }
            done = false;
            TrackList pendingContents;
            selected.OpenPlaylist(context, globalId, [&](mc_result result, TrackList rows, std::string_view) {
                status = result;
                pendingContents = std::move(rows);
                done = true;
            });
            selected.SelectSources({ 7 });
            if (!await([&] {
                    return done;
                }) ||
                status != MC_OK || pendingContents.Size() != 3)
            {
                return failure(__LINE__);
            }
            done = false;
            selected.ListPlaylists(context, [&](mc_result result, std::vector<PlaylistEntry>, std::string_view) {
                status = result;
                done = true;
            });
            selected.SelectSources({});
            if (!await([&] {
                    return done;
                }) ||
                status != MC_ERROR_CANCELLED)
            {
                return failure(__LINE__);
            }


            for (const int32_t source : { 0, 7 }) {
                const int64_t matchingId = source == 0 ? fileId : providerId;
                const int64_t duplicates[] { matchingId, matchingId };
                create.ownership = MC_PLAYLIST_SOURCE;
                create.source_id = source;
                write = {};
                if (mc_library_create_playlist_async(context.Get(), selected.Get(), &create, duplicates, 2,
                        receiveWrite, &write, &request) != MC_OK ||
                    !writeMatches(MC_OK))
                {
                    return failure(__LINE__);
                }
                const auto ownedId = write.id;
                for (const std::vector<int64_t> invalid : { std::vector<int64_t> { matchingId, INT64_MAX },
                         std::vector<int64_t> { matchingId, source == 0 ? providerId : fileId } })
                {
                    for (unsigned operation = 0; operation < 3; ++operation) {
                        int64_t before = 0;
                        {
                            db::Statement count("SELECT COUNT(*) FROM playlists", fixture);
                            if (count.Step() != db::Row) {
                                return failure(__LINE__);
                            }
                            before = count.ColumnInt64(0);
                        }
                        host.Dispatch();
                        const auto notificationsBefore = events->count;
                        write = {};
                        const auto submitted = operation == 0
                            ? mc_library_create_playlist_async(context.Get(), selected.Get(), &create, invalid.data(),
                                  invalid.size(), receiveWrite, &write, &request)
                            : operation == 1
                            ? mc_library_append_playlist_async(context.Get(), selected.Get(), ownedId, invalid.data(),
                                  invalid.size(), receiveWrite, &write, &request)
                            : mc_library_save_playlist_async(context.Get(), selected.Get(), ownedId, "",
                                  invalid.data(), invalid.size(), receiveWrite, &write, &request);
                        if (submitted != MC_OK || !writeMatches(MC_ERROR_INVALID_ARGUMENT) ||
                            !contents(ownedId, { matchingId, matchingId }))
                        {
                            return failure(__LINE__);
                        }
                        host.Dispatch();
                        db::Statement count("SELECT COUNT(*) FROM playlists", fixture);
                        if (count.Step() != db::Row || count.ColumnInt64(0) != before ||
                            events->count != notificationsBefore)
                        {
                            return failure(__LINE__);
                        }
                    }
                }
                write = {};
                if (mc_library_append_playlist_async(context.Get(), selected.Get(), ownedId, duplicates, 2,
                        receiveWrite, &write, &request) != MC_OK ||
                    !writeMatches(MC_OK) || !contents(ownedId, { matchingId, matchingId, matchingId, matchingId }))
                {
                    return failure(__LINE__);
                }
                write = {};
                if (mc_library_save_playlist_async(context.Get(), selected.Get(), ownedId, "", duplicates,
                        2, receiveWrite, &write, &request) != MC_OK ||
                    !writeMatches(MC_OK) || !contents(ownedId, { matchingId, matchingId }))
                {
                    return failure(__LINE__);
                }
                struct Listed {
                    bool done = false;
                    bool found = false;
                } listed;
                const auto receiveList = [](mc_result result, const mc_playlist_entry* rows, size_t count,
                                             const mc_error*, void* data) {
                    auto& listed = *static_cast<Listed*>(data);
                    if (result == MC_OK) {
                        for (size_t i = 0; i < count; ++i) {
                            listed.found |= rows[i].ownership == MC_PLAYLIST_SOURCE && rows[i].source_id == 0;
                        }
                    }
                    listed.done = true;
                };
                if (mc_library_list_playlists_async(context.Get(), selected.Get(), receiveList, &listed, &request) !=
                        MC_OK ||
                    !await([&] {
                        return listed.done;
                    }) ||
                    listed.found)
                {
                    return failure(__LINE__);
                }
                selected.SelectSources({ source });
                if (!contents(ownedId, { matchingId, matchingId })) {
                    return failure(__LINE__);
                }
                selected.SelectSources({});
                write = {};
                if (mc_library_delete_playlist_async(
                        context.Get(), selected.Get(), ownedId, receiveWrite, &write, &request) != MC_OK ||
                    !writeMatches(MC_OK))
                {
                    return failure(__LINE__);
                }
            }
            write = {};
            if (mc_library_delete_playlist_async(
                    context.Get(), selected.Get(), globalId, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_OK))
            {
                return failure(__LINE__);
            }
            selected.ClearScope();
        }
        context.ClearLibrary();
        return true;
    }

    /* use the same typed backend on both sides of a real socket to expose
    serialization losses independently of library differences. */
    bool checkBackendParity(const char* database) {
        using namespace musik::core;
        using namespace musik::core::api;
        CoreRuntime host;
        const auto settings = musik::core::Settings::ForComponent(prefs::components::Settings);
        const auto local = host.OpenFixtureLibrary();
        if (!local) {
            return failure(__LINE__);
        }
        const auto& localService = host.DefaultLocalService();
        Server server(false, localService);
        mc_remote_state connectionState = MC_REMOTE_DISCONNECTED;
        Context context(TestHostOptions(host.Queue()));
        /* a standalone library in a running engine must never submit work to the active backend. */
        {
            const auto library = Library::OpenLocal(context, musik::core::sdk::fs::pathToUtf8(
                musik::core::sdk::fs::pathFromUtf8(database).parent_path()), LibraryAccess::ReadOnly);
            const int64_t trackId = 1;
            mc_request_id read = 1;
            mc_request_id write = 1;
            bool called = false;
            const auto readStatus = mc_library_open_playlist_async(context.Get(), library.Get(), 1,
                [](mc_result, mc_track_list* result, const mc_error*, void* data) {
                    *static_cast<bool*>(data) = true;
                    mc_track_list_destroy(&result);
                },
                &called, &read);
            const auto writeStatus = mc_library_save_playlist_async(context.Get(), library.Get(), 1, "", &trackId, 1,
                [](mc_result, int64_t, const mc_error*, void* data) {
                    *static_cast<bool*>(data) = true;
                },
                &called, &write);
            if (readStatus != MC_ERROR_UNSUPPORTED || writeStatus != MC_ERROR_UNSUPPORTED || read || write ||
                context.Dispatch() != MC_OK || called)
            {
                return failure(__LINE__);
            }
        }
        RemoteSession session(server.Endpoint());

        const auto connect = [&] {
            connectionState = MC_REMOTE_CONNECTING;
            const auto request = session.Connect(context,
                [&](mc_result result, mc_remote_state state, std::string_view) {
                    connectionState = result == MC_OK ? state : MC_REMOTE_DISCONNECTED;
                });
            const bool completed = request && host.Await([&] {
                return context.Dispatch() == MC_OK && connectionState != MC_REMOTE_CONNECTING;
            });
            return completed && connectionState == MC_REMOTE_CONNECTED && session.State() == MC_REMOTE_CONNECTED;
        };
        if (!connect()) {
            return failure(__LINE__);
        }
        const auto remote = std::make_shared<const Library>(session.OpenLibrary());
        if (remote->Get()->instance->Service()->Indexer() != nullptr) {
            return failure(__LINE__);
        }

        for (const auto& library : { local, remote }) {
            context.SetLibrary(*library);
            const CategoryNameQuery initialCategory {
                .field = MC_TRACK_FIELD_ARTIST,
                .nameFilter = "Fixture",
            };
            const auto backend = library == local ? "local" : "remote";
            const auto matches = std::make_shared<bool>(false);
            const auto lookup = context.FilterCategoriesByName(initialCategory,
                [backend, matches](mc_result status, CategoryPage page, std::string_view diagnostic) {
                    const auto& rows = page.entries;
                    *matches = status == MC_OK && rows.size() == 1 && rows.front().value == "Fixture Artist";
                    if (!*matches) {
                        std::fprintf(stderr, "%s artist lookup failed, status=%d rows=%zu first='%s' error='%s'\n",
                            backend, static_cast<int>(status), rows.size(),
                            rows.empty() ? "" : rows.front().value.c_str(), std::string(diagnostic).c_str());
                    }
                });
            if (const auto status = context.Wait(lookup); status != MC_OK) {
                std::fprintf(stderr, "%s artist lookup wait failed, status=%d\n", backend, static_cast<int>(status));
                return failure(__LINE__);
            }
            if (!*matches) {
                return failure(__LINE__);
            }

            struct Categories {
                mc_result status = MC_ERROR_INTERNAL;
                std::vector<std::pair<int64_t, std::string>> rows;
                bool done = false;
            } categories;
            const auto deliver = [](mc_result result, const mc_category_page* page, const mc_error*, void* userData) {
                auto& output = *static_cast<Categories*>(userData);
                const auto* rows = page ? page->entries : nullptr;
                const auto count = page ? page->count : 0;
                output.status = result;
                for (size_t i = 0; i < count; ++i) {
                    output.rows.emplace_back(rows[i].key, std::string(rows[i].value.data, rows[i].value.length));
                }
                output.done = true;
            };
            mc_request_id request = 0;
            const auto ready = [&] {
                return host.Await(
                           [&] {
                               return context.Dispatch() == MC_OK && categories.done;
                           }) &&
                    categories.status == MC_OK;
            };
            auto categoryQuery = mc_related_categories_query MC_RELATED_CATEGORIES_QUERY_DEFAULT;
            categoryQuery.field = "genre";
            categoryQuery.filter.track_filter = "Evening";
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows[0].second != "Electronic")
            {
                return failure(__LINE__);
            }
            const mc_category_selection selection {
                .field = "genre",
                .key = categories.rows[0].first,
            };
            categories = {};
            categoryQuery.filter.track_filter = "Morning";
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows[0].second != "Ambient") {
                return failure(__LINE__);
            }
            LibraryFilter multiFilter;
            multiFilter.selections = { { selection.field, selection.key }, { selection.field, categories.rows[0].first },
                { selection.field, selection.key } };
            for (int64_t key = 100000; key < 101000; ++key) {
                multiFilter.selections.push_back({ selection.field, key });
            }
            TrackQuery multiQuery;
            multiQuery.filter = multiFilter;
            multiQuery.limit = 10;
            std::optional<mc_result> multiStatus;
            TrackPage multiPage;
            library->QueryTracks(context, multiQuery, [&](mc_result result, TrackPage page, std::string_view) {
                multiStatus = result;
                multiPage = std::move(page);
            });
            if (!host.Await([&] { return context.Dispatch() == MC_OK && multiStatus.has_value(); }) ||
                multiStatus != MC_OK || multiPage.Total() != 2 || multiPage.Size() != 2) {
                std::fprintf(stderr, "multi page kind=%d status=%d total=%zu rows=%zu\n",
                    library == local ? 0 : 1, (multiStatus ? static_cast<int>(*multiStatus) : -1), multiPage.Total(), multiPage.Size());
                return failure(__LINE__);
            }
            multiStatus.reset();
            TrackList multiTracks;
            library->OpenTrackSearch(context, TrackSearch { multiFilter },
                [&](mc_result result, TrackList tracks, std::string_view) {
                    multiStatus = result;
                    multiTracks = std::move(tracks);
                });
            if (!host.Await([&] { return context.Dispatch() == MC_OK && multiStatus.has_value(); }) ||
                multiStatus != MC_OK || multiTracks.Size() != 2) {
                return failure(__LINE__);
            }
            std::vector<mc_category_selection> alternatives;
            alternatives.reserve(multiFilter.selections.size());
            for (const auto& item : multiFilter.selections) {
                alternatives.push_back({
                    .field = selection.field,
                    .key = item.key,
                });
            }
            categories = {};
            categoryQuery.field = "artist";
            categoryQuery.filter.track_filter = nullptr;
            categoryQuery.filter.selections = alternatives.data();
            categoryQuery.filter.selection_count = alternatives.size();
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows[0].second != "Fixture Artist") {
                return failure(__LINE__);
            }

            categories = {};
            categoryQuery.field = "album";
            categoryQuery.filter.track_filter = "Morning";
            categoryQuery.filter.selections = &selection;
            categoryQuery.filter.selection_count = 1;
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || !categories.rows.empty())
            {
                return failure(__LINE__);
            }
            /* a custom output constrained by another custom field must work
            through both local and remote query execution. */
            categories = {};
            categoryQuery.field = "composer";
            categoryQuery.filter.track_filter = "Morning";
            categoryQuery.filter.selections = nullptr;
            categoryQuery.filter.selection_count = 0;
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.empty()) {
                return failure(__LINE__);
            }
            const mc_category_selection composer {
                .field = "composer",
                .key = categories.rows.front().first,
            };
            categories = {};
            categoryQuery.field = "language";
            categoryQuery.filter.selections = &composer;
            categoryQuery.filter.selection_count = 1;
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows.front().second != "eng") {
                return failure(__LINE__);
            }
            mc_library* selected = nullptr;
            if (mc_context_get_library(context.Get(), &selected) != MC_OK) { return failure(__LINE__); }
            const auto selectedOwner = std::unique_ptr<mc_library, void(*)(mc_library*)>(selected,
                [](mc_library* handle) { mc_library_destroy(&handle); });
            mc_library_source_filter sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
            mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
            scope.sources = &sources;
            if (mc_library_set_scope(selected, &scope) != MC_OK) { return failure(__LINE__); }
            categories = {};
            categoryQuery.field = "artist";
            categoryQuery.filter.track_filter = nullptr;
            categoryQuery.filter.selections = nullptr;
            categoryQuery.filter.selection_count = 0;
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || !categories.rows.empty())
            {
                return failure(__LINE__);
            }
            int32_t fileSource = 0;
            sources.ids = &fileSource;
            sources.count = 1;
            if (mc_library_set_scope(selected, &scope) != MC_OK) { return failure(__LINE__); }
            categories = {};
            categoryQuery.filter.track_filter = "Fixture";
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1)
            {
                return failure(__LINE__);
            }
            struct Saved {
                bool done = false;
                mc_result status = MC_ERROR_INTERNAL;
                int64_t id = 0;
            } saved;
            const auto savedCallback = [](mc_result result, int64_t id, const mc_error*, void* data) {
                auto& saved = *static_cast<Saved*>(data);
                saved = { true, result, id };
            };
            const auto waitSaved = [&] {
                return host.Await([&] { return context.Dispatch() == MC_OK && saved.done; });
            };
            auto create = mc_playlist_create_options MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
            create.name = "Owned scope fixture";
            create.ownership = MC_PLAYLIST_SOURCE;
            create.source_id = 7;
            if (mc_library_create_playlist_async(context.Get(), selected, &create, nullptr, 0,
                savedCallback, &saved, &request) != MC_OK || !waitSaved() || saved.status != MC_OK || saved.id <= 0) {
                return failure(__LINE__);
            }
            const auto ownedId = saved.id;
            struct Listed { bool done = false; bool found = false; mc_result status = MC_ERROR_INTERNAL; } listed;
            const auto listedCallback = [](mc_result status, const mc_playlist_entry* rows, size_t count,
                const mc_error*, void* data) {
                auto& listed = *static_cast<Listed*>(data);
                listed.status = status;
                for (size_t i = 0; i < count; ++i) {
                    if (rows[i].ownership == MC_PLAYLIST_SOURCE && rows[i].source_id == 7) { listed.found = true; }
                }
                listed.done = true;
            };
            const auto waitListed = [&] {
                return host.Await([&] { return context.Dispatch() == MC_OK && listed.done; }) && listed.status == MC_OK;
            };
            if (mc_library_list_playlists_async(context.Get(), selected, listedCallback, &listed, &request) != MC_OK ||
                !waitListed() || listed.found) { return failure(__LINE__); }
            int32_t providerSource = 7;
            sources.ids = &providerSource;
            if (mc_library_set_scope(selected, &scope) != MC_OK) { return failure(__LINE__); }
            listed = {};
            if (mc_library_list_playlists_async(context.Get(), selected, listedCallback, &listed, &request) != MC_OK ||
                !waitListed() || !listed.found) { return failure(__LINE__); }
            TrackList originalTracks;
            bool searchDone = false;
            mc_result searchStatus = MC_ERROR_INTERNAL;
            if (mc_library_clear_scope(selected) != MC_OK) { return failure(__LINE__); }
            library->OpenTrackSearch(context, {}, [&](mc_result status, TrackList rows, std::string_view) {
                searchStatus = status; originalTracks = std::move(rows); searchDone = true;
            });
            if (!host.Await([&] { return context.Dispatch() == MC_OK && searchDone; }) ||
                searchStatus != MC_OK || originalTracks.Size() == 0) { return failure(__LINE__); }
            const auto fileId = originalTracks.Id(0);
            saved = {};
            if (mc_library_append_playlist_async(context.Get(), selected, ownedId, &fileId, 1,
                savedCallback, &saved, &request) != MC_OK || !waitSaved() || saved.status != MC_ERROR_INVALID_ARGUMENT) {
                return failure(__LINE__);
            }
            saved = {};
            if (mc_library_create_playlist_async(context.Get(), selected, &create, &fileId, 1,
                savedCallback, &saved, &request) != MC_OK || !waitSaved() || saved.status != MC_ERROR_INVALID_ARGUMENT) {
                return failure(__LINE__);
            }
            saved = {};
            if (mc_library_delete_playlist_async(context.Get(), selected, ownedId, savedCallback, &saved, &request) != MC_OK ||
                !waitSaved() || saved.status != MC_OK) { return failure(__LINE__); }
        }
        context.ClearLibrary();

        TrackList localTracks, remoteTracks;
        TrackPage localPage, remotePage;
        mc_result status = MC_ERROR_INTERNAL;
        unsigned calls = 0;
        int64_t playlist = 0;
        const auto dispatch = [&](unsigned expected) {
            return host.Await([&] { return context.Dispatch() == MC_OK && calls == expected; }) && status == MC_OK;
        };
        const auto resultMatches = [](const TrackList& a, const TrackList& b) {
            if (a.Size() != b.Size()) {
                return failure(__LINE__);
            }
            for (size_t i = 0; i < a.Size(); ++i) {
                if (a.Id(i) != b.Id(i) || a.StartsAlbum(i) != b.StartsAlbum(i) ||
                    a.AlbumDurationSeconds(i) != b.AlbumDurationSeconds(i))
                {
                    return failure(__LINE__);
                }
            }
            return true;
        };
        const auto receiveResult = [&](TrackList& output) {
            return [&](mc_result result, TrackList value, std::string_view) {
                status = result;
                output = std::move(value);
                ++calls;
            };
        };
        const auto receivePage = [&](TrackPage& output) {
            return [&](mc_result result, TrackPage value, std::string_view) {
                status = result;
                output = std::move(value);
                ++calls;
            };
        };
        using Clock = std::chrono::steady_clock;
        const auto micros = [](Clock::time_point start) {
            return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        };
        std::vector<double> localSearchTimes, remoteSearchTimes, localReadTimes, remoteReadTimes;
        for (unsigned sample = 0; sample < 7; ++sample) {
            for (bool overRemote : { false, true }) {
                const auto& target = overRemote ? remote : local;
                auto& output = overRemote ? remoteTracks : localTracks;
                ProfilePhase searchProfile(sample == 6 ? (overRemote ? "remote_search" : "local_search") : nullptr);
                auto start = Clock::now();
                const auto expected = calls + 1;
                target->OpenTrackSearch(context, {}, receiveResult(output));
                if (!dispatch(expected)) {
                    return failure(__LINE__);
                }
                (overRemote ? remoteSearchTimes : localSearchTimes).push_back(micros(start));
                searchProfile.Finish();
                const TrackRange fields { 0, 1000, { MC_TRACK_FIELD_ID, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_RATING } };
                ProfilePhase readProfile(sample == 6 ? (overRemote ? "remote_page" : "local_page") : nullptr);
                start = Clock::now();
                const auto readExpected = calls + 1;
                output.Read(context, fields, receivePage(overRemote ? remotePage : localPage));
                if (!dispatch(readExpected)) {
                    return failure(__LINE__);
                }
                (overRemote ? remoteReadTimes : localReadTimes).push_back(micros(start));
                readProfile.Finish();
            }
            if (!localTracks.Size() || !resultMatches(localTracks, remoteTracks) || localPage.Size() != remotePage.Size()) {
                return failure(__LINE__);
            }
            for (size_t row = 0; row < localPage.Size(); ++row) {
                if (localPage.Id(row) != remotePage.Id(row)) {
                    return failure(__LINE__);
                }
                for (size_t field = 0; field < localPage.FieldCount(); ++field) {
                    if (localPage.Value(row, field) != remotePage.Value(row, field)) {
                        return failure(__LINE__);
                    }
                }
            }
        }

        /* The same ordered IDs cross both backends, including duplicates and a missing row. */
        const int64_t reordered[] = { localTracks.Id(0), localTracks.Id(0), INT64_MAX };
        for (bool overRemote : { false, true }) {
            auto result = (overRemote ? *remote : *local).MakeTrackList(reordered, 3);
            const auto expected = calls + 1;
            result.Read(context, { 0, 3, { MC_TRACK_FIELD_TITLE } }, receivePage(overRemote ? remotePage : localPage));
            if (!dispatch(expected)) {
                return failure(__LINE__);
            }
        }
        if (localPage.Size() != 3 || remotePage.Size() != 3 || localPage.Id(2) != INT64_MAX ||
            remotePage.Id(2) != INT64_MAX || localPage.Value(2, 0).data() || remotePage.Value(2, 0).data() ||
            localPage.Value(0, 0) != remotePage.Value(0, 0) || localPage.Value(1, 0) != remotePage.Value(1, 0))
        {
            return failure(__LINE__);
        }

        for (bool overRemote : { false, true }) {
            auto missing = (overRemote ? *remote : *local).MakeTrackList(reordered + 2, 1).Ref(0);
            const auto expected = calls + 1;
            missing.Read(context, { MC_TRACK_FIELD_TITLE }, receivePage(overRemote ? remotePage : localPage));
            if (!host.Await([&] { return context.Dispatch() == MC_OK && calls == expected; }) ||
                status != MC_ERROR_NOT_FOUND || (overRemote ? bool(remotePage) : bool(localPage)))
            {
                return failure(__LINE__);
            }
        }
        /* Embedded lyrics use the same projected query across the socket. */
        for (bool overRemote : { false, true }) {
            const auto& tracks = overRemote ? remoteTracks : localTracks;
            auto& page = overRemote ? remotePage : localPage;
            const auto expected = calls + 1;
            tracks.Read(context, { 0, 2, { MC_TRACK_FIELD_LYRICS } }, receivePage(page));
            if (!dispatch(expected) || page.Size() != 2) {
                return failure(__LINE__);
            }
        }
        size_t lyricsCount = 0;
        for (size_t row = 0; row < localPage.Size(); ++row) {
            const auto value = localPage.Track(row).Value(MC_TRACK_FIELD_LYRICS);
            if (value != remotePage.Track(row).Value(MC_TRACK_FIELD_LYRICS) ||
                (!value.empty() && value != "Fixture lyrics for track 1"))
            {
                return failure(__LINE__);
            }
            lyricsCount += !value.empty();
        }
        if (lyricsCount != 1) {
            return failure(__LINE__);
        }

        /* Genre projection is supported for both populated and empty results. */
        for (bool overRemote : { false, true }) {
            const auto& tracks = overRemote ? remoteTracks : localTracks;
            auto& page = overRemote ? remotePage : localPage;
            const auto expected = calls + 1;
            tracks.Read(context, { 0, 2, { MC_TRACK_FIELD_GENRE } }, receivePage(page));
            if (!dispatch(expected) || page.Size() != 2) {
                return failure(__LINE__);
            }
        }
        for (size_t row = 0; row < localPage.Size(); ++row) {
            if (localPage.ValueCount(row, 0) != remotePage.ValueCount(row, 0)) {
                return failure(__LINE__);
            }
            for (size_t value = 0; value < localPage.ValueCount(row, 0); ++value) {
                if (localPage.Value(row, 0, value) != remotePage.Value(row, 0, value)) {
                    return failure(__LINE__);
                }
            }
        }
        const auto emptyRemote = remote->MakeTrackList(nullptr, 0);
        const auto emptyGenreExpected = calls + 1;
        emptyRemote.Read(context, { 0, 1, { MC_TRACK_FIELD_GENRE } }, receivePage(remotePage));
        if (!dispatch(emptyGenreExpected) || !remotePage || remotePage.Size() || remotePage.FieldCount() != 1) {
            return failure(__LINE__);
        }
        const auto emptyExpected = calls + 1;
        emptyRemote.Read(context, {}, receivePage(remotePage));
        if (!dispatch(emptyExpected) || !remotePage || remotePage.Size() || remotePage.FieldCount() != 4) {
            return failure(__LINE__);
        }

        /* Preserve SQL NULL, explicit empty text, Unicode, and hidden membership
           through the same typed projection on both sides of the socket. */
        const int64_t edgeIds[] = { localTracks.Id(0), localTracks.Id(1) };
        const std::string longTitle = std::string("音楽 🎵 ") + std::string(65536, 'x');
        /* Seed metadata edge cases without passing test-only types into core. */
        db::Connection fixture;
        if (fixture.Open(database) != db::Okay) {
            return failure(__LINE__);
        }
        const auto mutate = [&](int64_t id, const std::string& title, bool visible) {
            db::Statement update("UPDATE tracks SET title=?, rating=NULL, visible=? WHERE id=?", fixture);
            update.BindText(0, title);
            update.BindInt32(1, visible ? 1 : 0);
            update.BindInt64(2, id);
            return update.Step() == db::Done && fixture.LastModifiedRowCount() == 1;
        };
        const auto readEdges = [&] {
            for (bool overRemote : { false, true }) {
                auto result = (overRemote ? *remote : *local).MakeTrackList(edgeIds, 2);
                const auto expected = calls + 1;
                result.Read(context, { 0, 2, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_RATING } },
                    receivePage(overRemote ? remotePage : localPage));
                if (!dispatch(expected)) {
                    return false;
                }
            }
            if (localPage.Size() != 2 || remotePage.Size() != 2) {
                return false;
            }
            for (size_t row = 0; row < 2; ++row) {
                for (size_t field = 0; field < 2; ++field) {
                    if (localPage.ValueCount(row, field) != remotePage.ValueCount(row, field) ||
                        bool(localPage.Value(row, field).data()) != bool(remotePage.Value(row, field).data()) ||
                        localPage.Value(row, field) != remotePage.Value(row, field))
                    {
                        return false;
                    }
                }
            }
            return true;
        };
        if (!mutate(edgeIds[0], "", true) || !mutate(edgeIds[1], longTitle, true) || !readEdges()) {
            return failure(__LINE__);
        }
        if (!remotePage.Value(0, 0).data() || !remotePage.Value(0, 0).empty() ||
            remotePage.Value(0, 1).data() || remotePage.Value(1, 0) != longTitle)
        {
            return failure(__LINE__);
        }
        if (!mutate(edgeIds[0], "", false) || !readEdges() || remotePage.Value(0, 0).data() ||
            remotePage.Id(0) != edgeIds[0] || remotePage.Value(1, 0) != longTitle)
        {
            return failure(__LINE__);
        }
        if (!mutate(edgeIds[0], "", true)) {
            return failure(__LINE__);
        }

        /* A write through either backend is visible through the other. */
        for (bool overRemote : { false, true }) {
            const uint32_t rating = overRemote ? MC_TRACK_RATING_MAX : 0;
            const auto expectedRating = calls + 1;
            (overRemote ? remoteTracks : localTracks).Ref(0).SetRating(context, rating,
                [&](mc_result result, std::string_view) {
                    status = result;
                    ++calls;
                });
            if (!dispatch(expectedRating)) {
                return failure(__LINE__);
            }
            const auto expectedRead = calls + 1;
            (overRemote ? localTracks : remoteTracks).Ref(0).Read(context, { MC_TRACK_FIELD_RATING }, receivePage(localPage));
            if (!dispatch(expectedRead) || localPage.Track(0).Rating() != rating) {
                return failure(__LINE__);
            }
        }

        const std::vector<int64_t> ids(10000, localTracks.Id(0));
        {
            ProfilePhase profile("save_playlist_10000");
            const auto expected = calls + 1;
            local->SavePlaylistByIds(context, 0, "API Baseline Playlist", ids,
                [&](mc_result result, int64_t id, std::string_view) { status = result; playlist = id; ++calls; });
            if (!dispatch(expected) || playlist <= 0) {
                return failure(__LINE__);
            }
        }
        std::vector<double> localPlaylistTimes, remotePlaylistTimes, queueTimes;
        /* restoration starts before authentication. give the native playback
        fixture a separate connection on its own host queue. */
        using Remote = library::RemoteLibraryService;
        const auto endpoint = server.Endpoint();
        auto appRemote = std::make_shared<Remote>("Playback", &host.Queue(), LibraryService::Scope::Shared,
            [endpoint, settings] {
                return Remote::ConnectionOptions {
                    .host = endpoint.host,
                    .websocketPort = endpoint.websocket_port,
                    .httpPort = static_cast<unsigned short>(
                        settings->GetInt(prefs::keys::RemoteLibraryHttpPort, Remote::DefaultHttpPort)),
                };
            });
        const auto transport = std::make_shared<TestTransport>();
        transport->state = musik::core::audio::PlaybackState::Stopped;
        /* playback and library completions share the runtime queue in the
        app. wait on that same queue for both instead of pumping a second one. */
        auto& playbackMessages = host.Queue();
        /* wait for authenticated identity before exposing remote IDs. */
        const std::vector<int64_t> savedIds { ids.front(), ids.front() };
        const auto restoredIds = [&](const audio::PlaybackQueue& queue) {
            const auto entries = queue.Entries();
            return std::equal(entries.begin(), entries.end(), savedIds.begin(), savedIds.end(),
                [](const auto& entry, int64_t id) { return entry.id == id; });
        };
        const auto sessionFile = sdk::fs::pathFromUtf8(GetDataDirectory()) / "playback-session.json";
        const nlohmann::json savedSession {
            { "version", 2 },
            { "sources", { remote->GetStatus().uuid } },
            { "tracks", { { 0, savedIds[0] }, { 0, savedIds[1] } } },
            { "index", 1 },
            { "position", 12.5 },
        };
        std::ofstream(sessionFile) << savedSession;
        settings->SetBool(prefs::keys::ResumePlaybackOnStartup, false);
        settings->SetBool(prefs::keys::SaveSessionOnExit, true);
        audio::LocalPlaybackService service(playbackMessages, appRemote, transport);
        service.Initialize();
        if (appRemote->GetConnectionState() != LibraryService::ConnectionState::Disconnected ||
            service.Queue().Count() != savedIds.size() || transport->starts != 0) {
            return failure(__LINE__);
        }
        const auto stoppedTransport = std::make_shared<TestTransport>();
        audio::LocalPlaybackService stoppedRestore(playbackMessages, appRemote, stoppedTransport);
        stoppedRestore.Initialize();
        stoppedRestore.Stop();
        const auto editedTransport = std::make_shared<TestTransport>();
        audio::LocalPlaybackService editedRestore(playbackMessages, appRemote, editedTransport);
        editedRestore.Initialize();
        auto editedPlayback = OpenFixturePlayback(*context.Get(), editedRestore);
        const auto editedQueue = editedPlayback.Queue();
        if (!editedQueue || editedPlayback.ClearQueue() != MC_OK) return failure(__LINE__);

        appRemote->Connect();
        if (!host.Await([&] { return appRemote->GetConnectionState() == LibraryService::ConnectionState::Connected; })) {
            return failure(__LINE__);
        }
        mc_library* handle = nullptr;
        if (ffi::OpenLibraryHandle(appRemote, &handle) != MC_OK) {
            return failure(__LINE__);
        }
        Library playbackLibrary(handle);
        /* changing application settings must not redirect existing queue IDs. */
        const auto originalUri = appRemote->GetTrackUri(ids.front(), "track.mp3");
        const auto port = settings->GetInt(prefs::keys::RemoteLibraryHttpPort, 7906);
        settings->SetInt(prefs::keys::RemoteLibraryHttpPort, port == 7906 ? 7907 : 7906);
        const auto afterEdit = appRemote->GetTrackUri(ids.front(), "track.mp3");
        settings->SetInt(prefs::keys::RemoteLibraryHttpPort, port);
        if (originalUri != afterEdit) {
            return failure(__LINE__);
        }

        const auto connected = ffi::CreateLibrary(appRemote);
        /* closing during metadata lookup or buffering must preserve the resume point. */
        for (bool buffer : { false, true }) {
            {
                auto earlyOutput = std::make_shared<TestTransport>();
                earlyOutput->Stop();
                earlyOutput->holdStartup = true;
                audio::LocalPlaybackService early(playbackMessages, appRemote, earlyOutput);
                early.Initialize();
                if (!restoredIds(early.Queue()) || earlyOutput->starts) {
                    return failure(__LINE__);
                }
                if (buffer && !host.Await([&] { return earlyOutput->starts == 1; })) {
                    return failure(__LINE__);
                }
            }
            if (nlohmann::json::parse(std::ifstream(sessionFile)) != savedSession) {
                return failure(__LINE__);
            }
        }
        service.RestoreSession(connected);
        stoppedRestore.RestoreSession(connected);
        editedRestore.RestoreSession(connected);
        TrackList queueTracks;
        const auto queueExpected = calls + 1;
        playbackLibrary.OpenPlaylist(context, playlist, receiveResult(queueTracks));
        if (!dispatch(queueExpected)) {
            return failure(__LINE__);
        }
        if (!host.Await([&] {
            host.Dispatch();
            return transport->starts == 1;
        }) || !restoredIds(service.Queue()) || service.Queue().CurrentIndex() != 1 || transport->position != 12.5 ||
            transport->lastStartMode != audio::ITransport::StartMode::Wait) {
            std::fprintf(stderr, "Remote restore: starts=%d index=%d position=%g mode=%d state=%d\n",
                int(transport->starts), int(service.Queue().CurrentIndex()), transport->position,
                int(transport->lastStartMode), int(appRemote->GetConnectionState()));
            return failure(__LINE__);
        }
        service.Stop();
        settings->SetBool(prefs::keys::SaveSessionOnExit, false);
        if (stoppedTransport->starts || editedTransport->starts) return failure(__LINE__);
        stoppedRestore.Shutdown();
        editedRestore.Shutdown();
        auto playback = OpenFixturePlayback(*context.Get(), service);
        for (unsigned sample = 0; sample < 7; ++sample) {
            for (bool overRemote : { false, true }) {
                ProfilePhase profile(sample == 6 ? (overRemote ? "remote_playlist_10000" : "local_playlist_10000") : nullptr);
                const auto start = Clock::now();
                const auto expected = calls + 1;
                (overRemote ? *remote : *local).OpenPlaylist(context, playlist, receiveResult(overRemote ? remoteTracks : localTracks));
                if (!dispatch(expected)) {
                    return failure(__LINE__);
                }
                (overRemote ? remotePlaylistTimes : localPlaylistTimes).push_back(micros(start));
            }
            if (localTracks.Size() != ids.size() || !resultMatches(localTracks, remoteTracks)) {
                return failure(__LINE__);
            }
            ProfilePhase profile(sample == 6 ? "replace_queue_10000" : nullptr);
            const auto start = Clock::now();
            if (playback.ReplaceQueue(queueTracks) != MC_OK || service.Queue().Count() != ids.size()) {
                return failure(__LINE__);
            }
            queueTimes.push_back(micros(start));
        }
        const auto expected = calls + 1;
        remote->DeletePlaylist(context, playlist,
            [&](mc_result result, int64_t, std::string_view) { status = result; ++calls; });
        if (!dispatch(expected)) {
            return failure(__LINE__);
        }
        const auto report = [](const char* name, std::vector<double> values) {
            std::sort(values.begin(), values.end());
            std::printf("%s: median_us=%.3f p95_us=%.3f samples=%zu\n", name,
                values[values.size() / 2], values.back(), values.size());
        };
        report("local_search", localSearchTimes);
        report("remote_search", remoteSearchTimes);
        report("local_page", localReadTimes);
        report("remote_page", remoteReadTimes);
        report("local_playlist_10000", localPlaylistTimes);
        report("remote_playlist_10000", remotePlaylistTimes);
        report("replace_queue_10000", queueTimes);

        if (!checkScopeAcceptance(context, host, *local, *remote, database)) {
            return failure(__LINE__);
        }

        /* hold the next metadata response until the owner has returned from
        dispatch. an old synchronous lookup needs the deadline to escape. */
        TrackList startupTracks;
        const auto startupExpected = calls + 1;
        playbackLibrary.OpenTrackSearch(context, {}, receiveResult(startupTracks));
        if (!dispatch(startupExpected) || startupTracks.Size() < 3) {
            return failure(__LINE__);
        }
        const int64_t startupIds[] { startupTracks.Id(0), startupTracks.Id(1), startupTracks.Id(2) };
        mc_track_list* startupRaw = nullptr;
        if (mc_library_make_track_list(playbackLibrary.Get(), startupIds, std::size(startupIds), &startupRaw) != MC_OK) {
            return failure(__LINE__);
        }
        TrackList startup(startupRaw);
        const auto setTrack = [](audio::LocalPlaybackService& playback, LibraryService::Shared source, int64_t id) {
            playback.Queue().RestoreEntries({ {
                .id = id,
                .library = ffi::CreateLibrary(source),
                .uuid = {},
            } });
        };
        /* Resume past an unopened database. Only the saved occurrence owns
           its seek time, even when the next local track has the same ID. */
        {
            const auto localView = ffi::CreateLibrary(localService);
            const auto unknown = "cd96b324-dda7-4208-9c66-1b960f53b12e";
            const auto id = startupIds[0];
            std::ofstream(sessionFile) << nlohmann::json {
                { "version", 2 }, { "sources", { unknown, localView->Uuid() } },
                { "tracks", { { 0, id }, { 1, id }, { 0, id }, { 1, id } } },
                { "index", 0 }, { "position", 12.5 },
            };
            settings->SetBool(prefs::keys::ResumePlaybackOnStartup, true);
            settings->SetBool(prefs::keys::SaveSessionOnExit, true);
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService mixed(playbackMessages, localService, output);
            mixed.Initialize();
            if (mixed.Queue().Count() != 4 || mixed.Queue().Available(0) ||
                !host.Await([&] { return output->starts == 1; }) || mixed.Queue().CurrentIndex() != 1 ||
                output->lastStartMode != audio::ITransport::StartMode::Immediate || output->position != 0) {
                return failure(__LINE__);
            }
            output->stream = audio::StreamState::Playing;
            output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
            if (!host.Await([&] { return !output->preparedUri.empty(); }) ||
                !output->nextStreamId || output->preparedUri != output->Uri()) {
                return failure(__LINE__);
            }
            /* A late event from the old player cannot select its identical successor. */
            const auto first = output->activeStreamId;
            output->StreamEvent.Publish(output->stream, output->Uri(), first);
            host.Dispatch();
            if (mixed.Queue().CurrentIndex() != 1) {
                return failure(__LINE__);
            }
            output->activeStreamId = output->nextStreamId;
            output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
            if (!host.Await([&] { return mixed.Queue().CurrentIndex() == 3; }) || mixed.Next() ||
                !mixed.Previous() || mixed.Queue().CurrentIndex() != 1 || !mixed.Next() ||
                mixed.Queue().CurrentIndex() != 3 || mixed.Queue().Count() != 4) {
                return failure(__LINE__);
            }
            mixed.SetRepeatMode(audio::RepeatMode::List);
            if (!mixed.Next() || mixed.Queue().CurrentIndex() != 1) {
                return failure(__LINE__);
            }
            mixed.Stop();
            mixed.SetRepeatMode(audio::RepeatMode::None);
            settings->SetBool(prefs::keys::ResumePlaybackOnStartup, false);
            settings->SetBool(prefs::keys::SaveSessionOnExit, false);
        }
        /* Verification can remove the saved row. A seek can also announce
           Playing before the decoder rejects a file. In both cases the next
           occurrence starts at the beginning, even when its ID is identical. */
        for (const bool deleted : { true, false }) {
            const auto id = startupIds[0];
            std::ofstream(sessionFile) << nlohmann::json {
                { "version", 2 }, { "sources", { ffi::CreateLibrary(localService)->Uuid() } },
                { "tracks", { { 0, deleted ? INT64_MAX : id }, { 0, id } } },
                { "index", 0 }, { "position", 12.5 },
            };
            settings->SetBool(prefs::keys::ResumePlaybackOnStartup, true);
            settings->SetBool(prefs::keys::SaveSessionOnExit, true);
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, localService, output);
            player.Initialize();
            if (!host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            if (!deleted) {
                if (output->position != 12.5) {
                    return failure(__LINE__);
                }
                const auto first = output->activeStreamId;
                output->PlaybackEvent.Publish(audio::PlaybackState::Playing, first);
                output->Stop();
                output->position = 0;
                output->StreamEvent.Publish(audio::StreamState::OpenFailed, output->Uri(), first);
                output->PlaybackEvent.Publish(audio::PlaybackState::Stopped, first);
                if (!host.Await([&] { return output->starts == 2; })) {
                    return failure(__LINE__);
                }
            }
            if (player.Queue().Count() != (deleted ? 1u : 2u) ||
                player.Queue().CurrentIndex() != (deleted ? 0u : 1u) || output->position != 0)
            {
                return failure(__LINE__);
            }
            settings->SetBool(prefs::keys::ResumePlaybackOnStartup, false);
            settings->SetBool(prefs::keys::SaveSessionOnExit, false);
        }
        /* A gapless transport can promote the next player while it is still
           buffering. Skip a broken file, but don't try every song on a broken device. */
        for (const auto reason : { audio::StreamState::OpenFailed, audio::StreamState::OutputFailed }) {
            const auto id = startupIds[0];
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, localService, output);
            const TrackListData tracks({ id, id, id }, ffi::CreateLibrary(localService));
            if (player.Play(tracks, 0) != MC_OK || !host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            output->StreamEvent.Publish(audio::StreamState::Playing, output->Uri(), output->activeStreamId);
            if (!host.Await([&] { return !!output->nextStreamId; })) {
                return failure(__LINE__);
            }
            const auto next = output->nextStreamId;
            output->StreamEvent.Publish(audio::StreamState::Buffering, output->Uri(), next);
            output->Stop();
            output->StreamEvent.Publish(reason, output->Uri(), next);
            output->PlaybackEvent.Publish(audio::PlaybackState::Stopped, next);
            host.Dispatch();
            host.Dispatch();
            const auto skip = reason == audio::StreamState::OpenFailed;
            if (output->starts != (skip ? 2u : 1u) || player.Queue().CurrentIndex() != (skip ? 2u : 1u)) {
                return failure(__LINE__);
            }
        }
        /* The host can receive Playing and Stopped in a single dispatch.
           A cached successor may be ready before the failure event arrives. */
        for (const bool deviceFailed : { false, true }) {
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, localService, output);
            const TrackListData tracks({ startupIds[0], startupIds[0] }, ffi::CreateLibrary(localService));
            if (player.Play(tracks, 0) != MC_OK || !host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            const auto first = output->activeStreamId;
            output->StreamEvent.Publish(audio::StreamState::Playing, output->Uri(), first);
            output->Stop();
            const auto end = deviceFailed ? audio::StreamState::OutputFailed : audio::StreamState::Finished;
            output->StreamEvent.Publish(end, output->Uri(), first);
            output->PlaybackEvent.Publish(audio::PlaybackState::Stopped, first);
            host.Dispatch();
            host.Dispatch();
            if (output->starts != (deviceFailed ? 1u : 2u) || output->nextStreamId) {
                return failure(__LINE__);
            }
        }
        /* a new start can precede publication of its stream event. the same
        numeric id in the previous library still requires a fresh lookup. */
        {
            const auto localSource = ffi::CreateLibrary(localService);
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, appRemote, output);
            const TrackListData tracks({ startupIds[0], startupIds[1], startupIds[0] },
                { localSource, connected, connected });
            if (player.Play(tracks, 0) != MC_OK || !host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            output->stream = audio::StreamState::Playing;
            output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
            if (!host.Await([&] { return !output->preparedUri.empty(); })) {
                return failure(__LINE__);
            }
            player.SetTimeChangeMode(audio::TimeChangeMode::Seek);
            player.SetPosition(15.0);
            player.Play(1);
            if (output->starts != 2 || player.GetPosition() != output->position) {
                return failure(__LINE__);
            }
            player.Play(2);
            if (output->starts != 2 || !host.Await([&] { return output->starts == 3; })) {
                return failure(__LINE__);
            }
        }
        /* appending after an unavailable tail must prepare the new occurrence.
        an edit can land after promotion but before event dispatch. */
        {
            auto localSource = ffi::CreateLibrary(localService);
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, localService, output);
            const auto id = startupIds[0];
            player.Queue().RestoreEntries({
                { .id = id, .library = localSource, .uuid = {} },
                { .id = id, .library = {}, .uuid = "cd96b324-dda7-4208-9c66-1b960f53b12e" },
            });
            player.Play(0);
            if (!host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            output->stream = audio::StreamState::Playing;
            output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
            host.Dispatch();
            const TrackListData duplicate({ id }, localSource);
            if (player.Insert(duplicate, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
                return failure(__LINE__);
            }
            host.Dispatch();
            if (!output->nextStreamId) {
                return failure(__LINE__);
            }
            const auto prepared = output->nextStreamId;
            if (player.Insert(duplicate, MC_PLAYBACK_TRACK_APPEND) != MC_OK || output->nextStreamId != prepared) {
                return failure(__LINE__);
            }
            output->activeStreamId = output->nextStreamId;
            output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
            if (player.Insert(duplicate, MC_PLAYBACK_TRACK_PLAY_NEXT) != MC_OK) {
                return failure(__LINE__);
            }
            host.Dispatch();
            if (player.Queue().CurrentIndex() != 3 || !output->nextStreamId || output->nextStreamId == prepared) {
                return failure(__LINE__);
            }
        }
        /* a transport can reject cached successors synchronously. keep
        advancing through the duplicates until a preparation succeeds. */
        {
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, localService, output);
            const TrackListData tracks(std::vector<int64_t>(128, startupIds[0]), ffi::CreateLibrary(localService));
            if (player.Play(tracks, 0) != MC_OK || !host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            output->rejectPreparations = 126;
            output->stream = audio::StreamState::Playing;
            output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
            if (!host.Await([&] { return !output->preparedUri.empty(); }) || output->rejectPreparations) {
                return failure(__LINE__);
            }
        }
        /* local playback reads metadata through the service and caches the snapshot. */
        {
            auto localTransport = std::make_shared<TestTransport>();
            localTransport->Stop();
            auto& localMessages = localService->GetMessageQueue();
            audio::LocalPlaybackService localPlayback(localMessages, localService, localTransport);
            setTrack(localPlayback, localService, startupIds[0]);
            localPlayback.Play(0);
            if (!host.Await([&] { return localTransport->starts == 1; })) {
                return failure(__LINE__);
            }
            localTransport->StreamEvent.Publish(audio::StreamState::Buffered, localTransport->Uri(), localTransport->activeStreamId);
            host.Dispatch();
            const auto first = localPlayback.GetPlaying();
            localPlayback.Play(0);
            if (!first || first->Id() != startupIds[0] || !first->Title().data() || localTransport->starts != 2) {
                return failure(__LINE__);
            }
            localPlayback.Stop();

            /* Hold a cold SQLite lookup while another thread replaces the queue. */
            setTrack(localPlayback, localService, startupIds[1]);
            struct Gate {
                std::promise<void> entered;
                std::promise<void> release;
                bool held = false;
            } gate;
            auto* db = localService->GetConnection().NativeHandle();
            sqlite3_trace_v2(db, SQLITE_TRACE_STMT, [](unsigned, void* data, void* statement, void*) {
                auto& gate = *static_cast<Gate*>(data);
                if (!gate.held && std::strstr(sqlite3_sql(static_cast<sqlite3_stmt*>(statement)), "t.bpm")) {
                    gate.held = true;
                    gate.entered.set_value();
                    gate.release.get_future().wait();
                }
                return 0;
            }, &gate);
            bool metadataCompleted = false;
            auto observed = localService->QueryCompleted.Subscribe([&](db::IQuery* query) {
                metadataCompleted |= query->Name() == library::query::TrackMetadataQuery::kQueryName;
            });
            localPlayback.Play(0);
            const auto deadline = std::chrono::seconds(2);
            const bool entered = gate.entered.get_future().wait_for(deadline) == std::future_status::ready;
            auto editQueue = std::async(std::launch::async, [&] { setTrack(localPlayback, localService, startupIds[0]); });
            const bool edited = editQueue.wait_for(deadline) == std::future_status::ready;
            gate.release.set_value();
            editQueue.get();
            const bool completed = host.Await([&] { return metadataCompleted; });
            sqlite3_trace_v2(db, 0, nullptr, nullptr);
            if (!entered || !edited || !completed || localTransport->starts != 2) return failure(__LINE__);
            observed.Reset();

            /* An edit during Start must preserve the occurrence that actually started. */
            std::promise<void> starting, editing;
            auto startingGate = starting.get_future();
            auto editingGate = editing.get_future();
            const auto trackLibrary = localPlayback.Queue().LibraryAt(0);
            auto prepend = std::async(std::launch::async, [&] {
                if (startingGate.wait_for(deadline) != std::future_status::ready) return;
                editing.set_value();
                localPlayback.Queue().Insert(TrackListData({ startupIds[1] }, trackLibrary), MC_PLAYBACK_TRACK_PREPEND);
            });
            localTransport->onStart = [&] {
                starting.set_value();
                editingGate.get();
            };
            localPlayback.Play(0);
            const bool started = host.Await([&] { return localTransport->starts == 3; });
            prepend.get();
            if (!started || localPlayback.Queue().CurrentIndex() != 1) return failure(__LINE__);
        }
        const auto startupCount = transport->starts;
        const auto startupStatus = playback.Play(startup, 0);
        if (startupStatus != MC_OK) {
            std::fprintf(stderr, "Remote startup playback rejected track %lld: %d\n",
                static_cast<long long>(startupIds[0]), static_cast<int>(startupStatus));
            return failure(__LINE__);
        }
        if (!host.Await([&] { return transport->starts == startupCount + 1; })) {
            std::fprintf(stderr, "Remote startup playback did not start track %lld: expected %u starts, got %u\n",
                static_cast<long long>(startupIds[0]), startupCount + 1, transport->starts);
            return failure(__LINE__);
        }
        server.HoldMetadata(startupIds[1]);
        std::mutex gateMutex;
        std::condition_variable gateChanged;
        bool returned = false;
        bool releasedWithoutTimeout = false;
        bool receivedMetadata = false;
        std::thread release([&] {
            receivedMetadata = server.WaitForHeldReply();
            std::unique_lock lock(gateMutex);
            releasedWithoutTimeout = gateChanged.wait_for(lock, std::chrono::seconds(2), [&] {
                return returned;
            });
            lock.unlock();
            if (receivedMetadata) {
                server.ReleaseHeld(false);
            }
        });
        transport->stream = musik::core::audio::StreamState::Playing;
        transport->StreamEvent.Publish(musik::core::audio::StreamState::Playing, transport->Uri(), transport->activeStreamId);
        host.Dispatch();
        {
            std::lock_guard lock(gateMutex);
            returned = true;
            gateChanged.notify_all();
        }
        release.join();
        if (!receivedMetadata || !releasedWithoutTimeout) {
            return failure(__LINE__);
        }
        if (!host.Await(
                [&] {
                    host.Dispatch();
                    return !transport->preparedUri.empty();
                }))
        {
            return failure(__LINE__);
        }
        /* Return to the previous occurrence after the third track is prefetched.
        A warm Previous must start without waiting for another network reply. */
        transport->preparedUri.clear();
        if (!service.Next() || service.Queue().CurrentIndex() != 1) return failure(__LINE__);
        transport->stream = audio::StreamState::Playing;
        transport->StreamEvent.Publish(audio::StreamState::Playing, transport->Uri(), transport->activeStreamId);
        if (!host.Await([&] {
            host.Dispatch();
            return !transport->preparedUri.empty();
        })) return failure(__LINE__);
        transport->position = 0;
        const auto beforePrevious = transport->starts;
        if (!service.Previous() || transport->starts != beforePrevious + 1 ||
            service.Queue().CurrentIndex() != 0) return failure(__LINE__);
        service.Stop();
        transport->PlaybackEvent.Publish(musik::core::audio::PlaybackState::Stopped, transport->activeStreamId);
        host.Dispatch();
        host.Dispatch();

        /* The local track ends before the remote metadata arrives. Natural
           completion should start the waiting track. Stop must cancel it. */
        for (const bool stop : { false, true }) {
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            audio::LocalPlaybackService player(playbackMessages, localService, output);
            const TrackListData tracks({ startupIds[0], startupIds[1] }, { ffi::CreateLibrary(localService), connected });
            if (player.Play(tracks, 0) != MC_OK || !host.Await([&] { return output->starts == 1; })) {
                return failure(__LINE__);
            }
            server.HoldMetadata(startupIds[1]);
            output->StreamEvent.Publish(audio::StreamState::Playing, output->Uri(), output->activeStreamId);
            host.Dispatch();
            if (!server.WaitForHeldReply()) {
                return failure(__LINE__);
            }
            output->Stop();
            output->PlaybackEvent.Publish(audio::PlaybackState::Stopped, output->activeStreamId);
            host.Dispatch();
            if (stop) {
                player.Stop();
            }
            bool delivered = false;
            auto listener = appRemote->QueryCompleted.Subscribe([&](db::IQuery* query) {
                if (dynamic_cast<library::query::TrackMetadataQuery*>(query)) {
                    delivered = true;
                }
            });
            if (!server.ReleaseHeld(false) || !host.Await([&] { return delivered; })) {
                return failure(__LINE__);
            }
            host.Dispatch();
            if (output->starts != (stop ? 1u : 2u) || player.Queue().CurrentIndex() != (stop ? 0u : 1u)) {
                return failure(__LINE__);
            }
        }
        /* stopping, replacement, and the deadline must retire the continuation,
        even though the network can still deliver the cancelled request's reply. */
        bool lateMetadata = false;
        auto metadataObserver = appRemote->QueryCompleted.Subscribe([&](db::IQuery* result) {
            auto* metadata = dynamic_cast<library::query::TrackMetadataQuery*>(result);
            if (metadata && metadata->Result() && metadata->Result()->Id() == startupIds[1]) {
                lateMetadata = true;
            }
        });
        for (unsigned scenario = 0; scenario < 3; ++scenario) {
            lateMetadata = false;
            server.HoldMetadata(startupIds[1]);
            const auto beforeStarts = transport->starts;
            if (scenario == 2) {
                settings->SetInt(prefs::keys::PlaybackTrackQueryTimeoutMs, 100);
            }
            if (playback.Play(startup, 1) != MC_OK || !server.WaitForHeldReply()) {
                return failure(__LINE__);
            }
            if (scenario == 0) {
                service.Stop();
            }
            else if (scenario == 1) {
                if (playback.Play(startup, 0) != MC_OK ||
                    !host.Await(
                        [&] {
                            host.Dispatch();
                            return transport->starts == beforeStarts + 1;
                        }))
                {
                    return failure(__LINE__);
                }
            }
            else {
                /* a marker queued with the same delay after the lookup runs after
                its timeout. keep the server response held until both dispatch. */
                struct Marker : runtime::IMessageTarget {
                    bool delivered = false;
                    void ProcessMessage(runtime::IMessage&) override { this->delivered = true; }
                } marker;
                playbackMessages.Register(&marker);
                playbackMessages.Post(runtime::Message::Create(&marker, 0), 100);
                const bool expired = host.Await([&] { return marker.delivered; });
                playbackMessages.Unregister(&marker);
                mc_playback_state state {};
                if (!expired || service.GetState(state) != MC_OK || state.stream != MC_PLAYBACK_STREAM_OPEN_FAILED) {
                    return failure(__LINE__);
                }
            }
            const auto expectedStarts = beforeStarts + (scenario == 1 ? 1 : 0);
            if (!server.ReleaseHeld(false) ||
                !host.Await(
                    [&] {
                        host.Dispatch();
                        return lateMetadata;
                    }) ||
                transport->starts != expectedStarts)
            {
                return failure(__LINE__);
            }
            service.Stop();
        }
        settings->SetInt(prefs::keys::PlaybackTrackQueryTimeoutMs, 30000);
        /* a row can move while its playback request waits on the remote library. */
        if (playback.ReplaceQueue(startup) != MC_OK) {
            return failure(__LINE__);
        }
        const auto queueBeforeMove = playback.Queue();
        const auto startsBeforeMove = transport->starts;
        lateMetadata = false;
        server.HoldMetadata(startupIds[1]);
        if (!queueBeforeMove || playback.PlayQueueEntry(*queueBeforeMove, 1) != MC_OK || !server.WaitForHeldReply() ||
            playback.Move(*queueBeforeMove, 1, 0) != MC_OK || !server.ReleaseHeld(false) ||
            !host.Await([&] {
                host.Dispatch();
                return lateMetadata && transport->starts == startsBeforeMove + 1;
            }) || service.Queue().CurrentIndex() != 0 ||
            playback.PlayQueueEntry(*queueBeforeMove, 1) != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }

        service.Stop();
        /* Replacing while a start is waiting for metadata keeps the original
        request. Hot swap chooses its exact duplicate, while a missing track
        continues outside the replacement queue. */
        const int64_t duplicates[] { startupIds[1], startupIds[0], startupIds[1] };
        const auto repeated = playbackLibrary.MakeTrackList(duplicates, std::size(duplicates));
        const auto omitted = playbackLibrary.MakeTrackList(startupIds, 1);
        for (const bool offQueue : { false, true }) {
            const auto before = transport->starts;
            server.HoldMetadata(startupIds[1]);
            if (playback.Play(startup, 1) != MC_OK || !server.WaitForHeldReply()) return failure(__LINE__);
            const auto result = offQueue ? playback.ReplaceQueue(omitted) : playback.HotSwapQueue(repeated, 2);
            if (!server.ReleaseHeld(false) || result != MC_OK ||
                !host.Await([&] { return transport->starts == before + 1; })) return failure(__LINE__);
            transport->stream = audio::StreamState::Buffered;
            transport->StreamEvent.Publish(transport->stream, transport->Uri(), transport->activeStreamId);
            host.Dispatch();
            const auto track = service.GetPlaying();
            if (!track || track->Id() != startupIds[1] ||
                service.Queue().CurrentIndex() != (offQueue ? audio::PlaybackQueue::NoPosition : 2))
            {
                return failure(__LINE__);
            }
            service.Stop();
            transport->PlaybackEvent.Publish(audio::PlaybackState::Stopped, transport->activeStreamId);
            host.Dispatch();
        }
        /* restoring a position must seek the new stream after its metadata arrives. */
        server.HoldMetadata(startupIds[0]);
        setTrack(service, appRemote, startupIds[0]);
        const auto beforePrepare = transport->starts;
        const auto beforePosition = transport->position;
        service.Prepare(0, 17.5);
        if (!server.WaitForHeldReply() || transport->position != beforePosition || transport->starts != beforePrepare ||
            !server.ReleaseHeld(false) || !host.Await([&] {
                host.Dispatch();
                return transport->starts == beforePrepare + 1;
            }) || transport->position != 17.5 || transport->lastStartMode != audio::ITransport::StartMode::Wait)
        {
            return failure(__LINE__);
        }
        service.Stop();
        /* destroying playback discards a held metadata continuation. */
        lateMetadata = false;
        server.HoldMetadata(startupIds[1]);
        auto destroyedTransport = std::make_shared<TestTransport>();
        {
            runtime::MessageQueue destroyedMessages;
            audio::LocalPlaybackService destroyed(destroyedMessages, appRemote, destroyedTransport);
            setTrack(destroyed, appRemote, startupIds[1]);
            destroyed.Play(0);
            if (!server.WaitForHeldReply()) {
                return failure(__LINE__);
            }
        }
        const auto destroyedStarts = destroyedTransport->starts;
        if (!server.ReleaseHeld(false) ||
            !host.Await([&] { host.Dispatch(); return lateMetadata; }) ||
            destroyedTransport->starts != destroyedStarts)
        {
            return failure(__LINE__);
        }
        metadataObserver.Reset();
        settings->SetInt(prefs::keys::PlaybackTrackQueryTimeoutMs, 30000);
        transport->PlaybackEvent.Publish(musik::core::audio::PlaybackState::Stopped, transport->activeStreamId);
        host.Dispatch();
        host.Dispatch();

        /* Two occurrences share an ID across the remote and local services.
           Losing the active service should advance only the playing queue. */
        auto advancingOutput = std::make_shared<TestTransport>();
        advancingOutput->Stop();
        audio::LocalPlaybackService advancing(playbackMessages, appRemote, advancingOutput);
        advancing.Initialize();
        const auto localSource = ffi::CreateLibrary(localService);
        const auto incoming = startupIds[0];
        const TrackListData mixedTracks({ incoming, incoming, incoming }, { connected, connected, localSource });
        if (advancing.Play(mixedTracks, 0) != MC_OK ||
            !host.Await([&] { return advancingOutput->starts == 1; })) {
            return failure(__LINE__);
        }
        advancingOutput->stream = audio::StreamState::Playing;
        advancingOutput->StreamEvent.Publish(advancingOutput->stream, advancingOutput->Uri(), advancingOutput->activeStreamId);
        if (!host.Await([&] { return !advancingOutput->preparedUri.empty(); }) ||
            !advancingOutput->nextStreamId) {
            return failure(__LINE__);
        }

        const auto remoteUri = advancingOutput->Uri();
        /* A lost library must clear a buffering track even without a stop event. */
        unsigned trackChanges = 0;
        const auto bufferingStart = transport->starts;
        const std::vector trackEvents { MC_PLAYBACK_CHANGED_TRACK };
        auto trackListener = playback.RegisterListener([&](const mc_playback_event&) { ++trackChanges; }, trackEvents);
        if (playback.Play(queueTracks, 0) != MC_OK ||
            !host.Await(
                [&] {
                    host.Dispatch();
                    return transport->starts == bufferingStart + 1;
                }))
        {
            return failure(__LINE__);
        }
        transport->state = musik::core::audio::PlaybackState::Stopped;
        transport->stream = musik::core::audio::StreamState::Buffering;
        transport->StreamEvent.Publish(musik::core::audio::StreamState::Buffering, transport->Uri(), transport->activeStreamId);
        host.Dispatch();
        host.Dispatch();
        if (trackChanges != 1 || !playback.CurrentTrack()) {
            return failure(__LINE__);
        }
        appRemote->Disconnect();
        if (!host.Await([&] {
            host.Dispatch();
            return trackChanges == 2;
        }) || playback.CurrentTrack() || service.GetPlaying()) {
            return failure(__LINE__);
        }
        trackListener.UnregisterListener();
        if (!host.Await([&] { return advancingOutput->starts == 2; }) ||
            advancing.Queue().Count() != 3 || advancing.Queue().CurrentIndex() != 2 ||
            advancing.Queue().Available(0) || advancing.Queue().Available(1) ||
            advancingOutput->Uri() == remoteUri) {
            return failure(__LINE__);
        }
        advancingOutput->stream = audio::StreamState::Playing;
        advancingOutput->StreamEvent.Publish(advancingOutput->stream, advancingOutput->Uri(), advancingOutput->activeStreamId);
        host.Dispatch();
        library::Library::Shared playingSource;
        if (!advancing.GetActiveTrack(&playingSource) || !playingSource->SameLibrary(*localSource)) {
            return failure(__LINE__);
        }
        advancing.Stop();

        /* Hold a reply across disconnect and reconnect before opening the replacement library. */
        TrackList lateTracks;
        const auto lateExpected = calls + 1;
        remote->OpenTrackSearch(context, { kHeldSearch }, receiveResult(lateTracks));
        if (!server.WaitForHeldReply() || session.Disconnect() != MC_OK || !connect() ||
            !server.ReleaseHeld(false) ||
            !host.Await([&] { return context.Dispatch() == MC_OK && calls == lateExpected; }) ||
            status != MC_ERROR_IO || lateTracks)
        {
            return failure(__LINE__);
        }

        /* the same result can read and write again once its database is back. */
        const auto readExpected = calls + 1;
        remoteTracks.Read(context, { 0, 1, { MC_TRACK_FIELD_TITLE } }, receivePage(remotePage));
        if (!dispatch(readExpected) || !remotePage || remotePage.Size() != 1) {
            return failure(__LINE__);
        }

        const auto writeExpected = calls + 1;
        remoteTracks.Ref(0).SetRating(context, 0,
            [&](mc_result result, std::string_view) {
                status = result;
                ++calls;
            });
        if (!dispatch(writeExpected)) {
            return failure(__LINE__);
        }

        const auto newLibrary = session.OpenLibrary();
        const auto newExpected = calls + 1;
        newLibrary.OpenTrackSearch(context, {}, receiveResult(remoteTracks));
        if (!dispatch(newExpected) || !remoteTracks) {
            return failure(__LINE__);
        }
        return context.Shutdown() == MC_OK;
    }

    bool checkSharedQueueFile() {
        using namespace musik::core;
        using namespace musik::core::api;

        const auto file = sdk::fs::pathFromUtf8(GetDataDirectory()) / "playback-session.json";
        nlohmann::json saved {
            { "version", 2 },
            { "sources", { "ae92681e-a95f-4884-a02b-877cbf62d357" } },
            { "tracks", { { 0, 42 } } },
            { "index", -1 },
            { "position", 0 },
        };

        /* simulate another player saving between this player's startup and exit.
        cover both an empty queue deleting the file and a restored queue replacing it. */
        for (size_t count : { 0, 1 }) {
            runtime::MessageQueue host;
            auto options = TestHostOptions(host);
            options.services = MC_SERVICE_PLAYBACK;
            {
                Context context(options);
                const auto queue = context.GetPlayback().Queue();
                if ((queue ? queue->Size() : 0) != count) {
                    return failure(__LINE__);
                }
                saved["tracks"][0][1] = 42 + count;
                std::ofstream(file) << saved;
            }
            const auto actual = nlohmann::json::parse(std::ifstream(file), nullptr, false);
            if (actual.is_discarded() || actual != saved) {
                return failure(__LINE__);
            }
        }
        return true;
    }

    bool checkBackgroundQueueRestore() {
        using namespace musik::core;
        using namespace musik::core::api;

        /* both libraries have a track 42. only rows from the authenticated
        library should become readable, even if the host never selects it. */
        const auto file = sdk::fs::pathFromUtf8(GetDataDirectory()) / "playback-session.json";
        std::ofstream(file) << nlohmann::json {
            { "version", 2 },
            { "sources", { "ae92681e-a95f-4884-a02b-877cbf62d357", "12345678-1234-4123-8123-123456789abc" } },
            { "tracks", { { 0, 42 }, { 1, 42 }, { 0, 42 } } },
            { "index", -1 },
            { "position", 0 },
        };
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_PLAYBACK;
        Context context(options);
        auto playback = context.GetPlayback();
        const auto initial = playback.Queue();
        if (!initial || initial->Size() != 3 || initial->Tracks().Id(0) || initial->Tracks().Id(1)) {
            return failure(__LINE__);
        }

        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        auto displayed = playback.Queue();
        auto listener = playback.RegisterQueueListener([&](const mc_play_queue_event&) {
            displayed = playback.Queue();
        });
        Server first(true);
        auto endpoint = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        endpoint.host = "127.0.0.1";
        endpoint.websocket_port = first.Port();
        endpoint.max_pending_queries = 1;
        RemoteSession session(endpoint);
        std::optional<mc_result> result;
        const auto connected = [&](mc_result status, mc_remote_state, std::string_view) { result = status; };
        session.Connect(context, connected);
        if (!wait([&] { return result && displayed && !displayed->SameEntries(*initial); }) ||
            result != MC_OK || displayed->Size() != 3 || displayed->Tracks().Id(0) != 42 ||
            displayed->Tracks().Id(1) || displayed->Tracks().Id(2) != 42)
        {
            return failure(__LINE__);
        }

        /* the second server fails its first handshake. automatic recovery
        must notify the queue even without a remote session listener. */
        std::atomic<unsigned> attempts = 0;
        std::atomic<bool> accept = true;
        Server second(true, {}, {}, false, false, {}, [&] { return ++attempts > 1 && accept; });
        second.UseTestUuid(true);
        endpoint.websocket_port = second.Port();
        RemoteSession retry(endpoint);
        result.reset();
        retry.Connect(context, connected);
        if (!wait([&] { return result && displayed && displayed->Tracks().Id(1) == 42; }) ||
            result != MC_ERROR_IO || context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL ||
            playback.Status().destination != MC_PLAYBACK_DESTINATION_LOCAL)
        {
            return failure(__LINE__);
        }

        /* One more handle shares the first server's only query slot. Reading
           the page must fill both caches without issuing concurrent requests. */
        const int64_t id = 42;
        const auto additional = session.OpenLibrary().MakeTrackList(&id, 1);
        if (playback.InsertResult(additional, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            return failure(__LINE__);
        }
        const auto tracks = playback.Queue()->Tracks();
        if (!tracks.Ref(0).GetLibrary().SameLibrary(session.OpenLibrary()) ||
            !tracks.Ref(1).GetLibrary().SameLibrary(retry.OpenLibrary()))
        {
            return failure(__LINE__);
        }
        result.reset();
        tracks.Read(context, { 0, 4, { MC_TRACK_FIELD_TITLE } },
            [&](mc_result status, TrackPage page, std::string_view) {
                bool readable = status == MC_OK && page.Size() == 4;
                for (size_t i = 0; readable && i < page.Size(); ++i) {
                    readable = page.Track(i).Title() == "Origin";
                }
                result = readable ? MC_OK : MC_ERROR_INTERNAL;
            });
        if (!wait([&] { return result.has_value(); }) || result != MC_OK ||
            !additional.CachedTrack(0, { MC_TRACK_FIELD_TITLE }) || !tracks.CachedTrack(0, { MC_TRACK_FIELD_TITLE })) {
            return failure(__LINE__);
        }

        /* a failed retry leaves the same rows offline. the UI should keep its
        loaded pages until the server actually becomes available again. */
        const auto online = playback.Queue();
        if (retry.Disconnect() != MC_OK ||
            !wait([&] { return displayed && !displayed->SameEntries(*online); }))
        {
            return failure(__LINE__);
        }
        const auto offline = playback.Queue();
        const auto cached = tracks.CachedTrack(1, { MC_TRACK_FIELD_TITLE });
        if (!cached || cached->Title() != "Origin") {
            return failure(__LINE__);
        }
        accept = false;
        result.reset();
        retry.Connect(context, connected);
        if (!wait([&] { return result.has_value(); }) || result != MC_ERROR_IO ||
            !playback.Queue()->SameEntries(*offline))
        {
            return failure(__LINE__);
        }
        accept = true;
        return wait([&] {
            return displayed && !displayed->SameEntries(*offline) &&
                displayed->Tracks().Ref(1).GetLibrary().GetStatus().state == MC_LIBRARY_CONNECTED;
        });
    }

    bool checkRemoteReconnect() {
        using namespace musik::core;
        using namespace musik::core::api;
        runtime::MessageQueue host;
        Context context(TestHostOptions(host));
        if (mc_context_bind_dispatcher(context.Get()) != MC_OK) {
            return failure(__LINE__);
        }
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };

        /* a server restart during login must not be reported as a rejected password. */
        for (const bool rejected : { false, true }) {
            namespace close = websocketpp::close::status;
            Server peer;
            peer.CloseNextLogin(rejected ? close::policy_violation : close::going_away);
            mc_remote_session_options endpoint = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            endpoint.host = "127.0.0.1";
            endpoint.websocket_port = peer.Port();
            RemoteSession login(endpoint);
            const auto expected = rejected ? MC_REMOTE_AUTHENTICATION_FAILED : MC_REMOTE_DISCONNECTED;
            std::optional<bool> correct;
            login.Connect(context, [&](mc_result result, mc_remote_state state, std::string_view detail) {
                correct = result == MC_ERROR_IO && state == expected &&
                    (detail.find("password") != std::string_view::npos) == rejected;
            });
            if (!wait([&] {
                    return correct.has_value();
                }) ||
                !*correct || login.State() != expected)
            {
                return failure(__LINE__);
            }
        }

        /* reject the first handshake, then drop an authenticated connection
        with a query in flight. neither recovery needs another connect call. */
        std::atomic<unsigned> attempts = 0;
        Server server(true, {}, {}, false, false, {}, [&] { return ++attempts > 1; });
        mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "127.0.0.1";
        options.websocket_port = server.Port();
        RemoteSession session(options);
        unsigned connected = 0;
        auto listener = session.RegisterListener(context, [&](const mc_remote_session_event& event) {
            if (event.payload.state == MC_REMOTE_CONNECTED) {
                ++connected;
            }
        });
        unsigned completions = 0;
        std::optional<mc_result> initial;
        session.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) {
            ++completions;
            initial = status;
        });
        if (!wait([&] { return initial.has_value(); }) || initial != MC_ERROR_IO ||
            !wait([&] { return connected == 1; }) || attempts != 2)
        {
            return failure(__LINE__);
        }

        auto library = session.OpenLibrary();
        std::optional<mc_result> result;
        const auto received = [&](mc_result status, TrackList, std::string_view) { result = status; };
        library.OpenTrackSearch(context, { kHeldSearch }, received);
        if (!server.ReleaseHeld(true) || !wait([&] { return result.has_value(); }) || result != MC_ERROR_IO ||
            !wait([&] { return connected == 2; }) || attempts != 3 || completions != 1)
        {
            return failure(__LINE__);
        }

        result.reset();
        library.OpenTrackSearch(context, {}, received);
        return wait([&] { return result.has_value(); }) && result == MC_OK && session.Disconnect() == MC_OK &&
            session.State() == MC_REMOTE_DISCONNECTED;
    }

    /* keep protocol rejection distinct from a network failure and preserve
    callback-scoped version details even if the caller releases the session. */
    bool checkRemoteVersions() {
        using namespace musik::core;
        using namespace musik::core::api;
        runtime::MessageQueue host;
        Context context(TestHostOptions(host));
        if (mc_context_bind_dispatcher(context.Get()) != MC_OK) return false;
        const auto required = std::to_string(MUSIKCUBE_VERSION_MAJOR) + "." +
            std::to_string(MUSIKCUBE_VERSION_MINOR);
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        for (const auto& version : { std::to_string(MUSIKCUBE_VERSION_MAJOR + 1) + ".0.0",
            std::to_string(MUSIKCUBE_VERSION_MAJOR) + "." + std::to_string(MUSIKCUBE_VERSION_MINOR + 1) + ".0",
            std::string("invalid-version") })
        {
            Server server(false, {}, version, true);
            auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            options.host = "127.0.0.1";
            options.websocket_port = server.Port();
            auto session = std::make_unique<RemoteSession>(options);
            std::optional<mc_result> status;
            mc_remote_state finalState = MC_REMOTE_DISCONNECTED;
            mc_remote_state observedState = MC_REMOTE_DISCONNECTED;
            std::string message;
            unsigned completions = 0;
            auto sessionListener = session->RegisterListener(context, [&](const mc_remote_session_event& notification) { observedState = notification.payload.state; });
            session->Connect(context, [&](mc_result result, mc_remote_state state, std::string_view error) {
                status = result;
                finalState = state;
                message.assign(error);
                ++completions;
            });
            if (!wait([&] { return status.has_value(); }) || !server.WaitForClosed() || status != MC_ERROR_UNSUPPORTED ||
                finalState != MC_REMOTE_INCOMPATIBLE_VERSION ||
                !wait([&] { return observedState == MC_REMOTE_INCOMPATIBLE_VERSION; }) ||
                session->State() != MC_REMOTE_INCOMPATIBLE_VERSION || message.find(version) == std::string::npos ||
                message.find(required) == std::string::npos || message.find("Incompatible") == std::string::npos ||
                message.find("Connect to server") == std::string::npos)
            {
                std::fprintf(stderr, "version mismatch status=%d state=%u message=%s\n",
                    status.value_or(MC_ERROR_BUSY), finalState, message.c_str());
                return failure(__LINE__);
            }
            session.reset();
            if (context.Dispatch() != MC_OK || completions != 1) {
                return failure(__LINE__);
            }
        }
        /* delivery owns its version details after the session has been released,
        rather than consulting a dead or reconnected transport during dispatch. */
        {
            const auto version = std::to_string(MUSIKCUBE_VERSION_MAJOR + 2) + ".0.0";
            Server server(false, {}, version);
            auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            options.host = "127.0.0.1";
            options.websocket_port = server.Port();
            auto session = std::make_unique<RemoteSession>(options);
            std::optional<mc_result> status;
            std::string message;
            host.Dispatch();
            session->Connect(context, [&](mc_result result, mc_remote_state, std::string_view error) {
                status = result;
                message.assign(error);
            });
            /* this session has no observer; its only host wakeup selects the
            connect terminal. drain that wakeup without dispatching completion. */
            host.WaitAndDispatch(5000);
            if (session->State() != MC_REMOTE_INCOMPATIBLE_VERSION) {
                return failure(__LINE__);
            }
            session.reset();
            if (!wait([&] { return status.has_value(); }) || status != MC_ERROR_UNSUPPORTED ||
                message.find(version) == std::string::npos)
            {
                return failure(__LINE__);
            }
        }
        /* patch-only differences remain compatible; reporting must not tighten
        the existing protocol policy while making a mismatch actionable. */
        /* a cancelled connection request reports its state once. the socket can finish connecting afterward. */
        {
            std::promise<void> attempting;
            std::promise<void> resume;
            Server held(Server::PlaybackScript{}, [&] {
                attempting.set_value();
                resume.get_future().wait();
                return true;
            });
            auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            options.host = "127.0.0.1";
            options.websocket_port = held.Port();
            RemoteSession session(options);
            mc_remote_state observed = MC_REMOTE_DISCONNECTED;
            unsigned calls = 0;
            bool cancelled = false;
            auto stateListener = session.RegisterListener(context, [&](const mc_remote_session_event& notification) { observed = notification.payload.state; });
            const auto request = session.Connect(context, [&](mc_result status, mc_remote_state state, std::string_view) {
                cancelled = status == MC_ERROR_CANCELLED && state == MC_REMOTE_DISCONNECTED;
                ++calls;
            });
            const bool paused = attempting.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready;
            const bool dispatched = paused && context.Cancel(request) == MC_OK && context.Dispatch() == MC_OK;
            resume.set_value();
            if (!dispatched || !cancelled || !wait([&] { return observed == MC_REMOTE_CONNECTED; }) || calls != 1) {
                return failure(__LINE__);
            }
        }
        for (const auto* uuid : { "", "invalid-uuid" }) {
            Server server(false, {}, {}, false, false, {}, {}, uuid);
            auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
            options.host = "127.0.0.1";
            options.websocket_port = server.Port();
            RemoteSession session(options);
            std::optional<mc_result> status;
            session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { status = result; });
            if (!wait([&] { return status.has_value(); }) || status != MC_ERROR_UNSUPPORTED ||
                session.State() != MC_REMOTE_INCOMPATIBLE_VERSION)
            {
                return failure(__LINE__);
            }
        }
        Server compatible(false, {}, required + ".999");
        auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "127.0.0.1";
        options.websocket_port = compatible.Port();
        RemoteSession session(options);
        std::optional<mc_result> status;
        session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { status = result; });
        return wait([&] { return status.has_value(); }) && status == MC_OK && session.State() == MC_REMOTE_CONNECTED;
    }

    bool checkPlaylistInsertion(const mc_plugin_library_service& host, musik::core::db::Connection& db) {
        using namespace musik::core::db;
        constexpr int64_t playlist = 987657;
        const int64_t abc[] { 987661, 987662, 987663 };
        const int64_t x = 987664;
        if (db.Execute("INSERT INTO playlists (id,name) VALUES (987657,'Order')") != Okay ||
            db.Execute("INSERT INTO tracks (id,external_id,visible) VALUES "
                "(987661,'A',1),(987662,'B',1),(987663,'C',1),(987664,'X',1)") != Okay ||
            host.append_playlist(host.context, playlist, abc, 3, 0) != MC_OK)
        {
            return failure(__LINE__);
        }

        const auto orderIs = [&](std::string_view expected) {
            Statement entries("SELECT group_concat(track_external_id,',') FROM "
                "(SELECT track_external_id FROM playlist_tracks WHERE playlist_id=? ORDER BY sort_order,id)", db);
            entries.BindInt64(0, playlist);
            return entries.Step() == Row && entries.ColumnText(0) == expected;
        };

        /* deletion leaves B and C with keys 1 and 2. visible offset 1 now means before C. */
        constexpr std::string_view removeA = R"({"name":"RemovePlaylistRowsQuery","options":{"playlistId":987657,"rows":[0]}})";
        bool removed = false;
        const auto receive = [](void* data, mc_string_view text) {
            *static_cast<bool*>(data) = nlohmann::json::parse(text.data, text.data + text.length).at("result") == MC_OK;
        };
        if (host.run_query(host.context, { removeA.data(), removeA.size() }, receive, &removed) != MC_OK || !removed ||
            host.append_playlist(host.context, playlist, &x, 1, 1) != MC_OK || !orderIs("B,X,C"))
        {
            return failure(__LINE__);
        }

        /* hidden and unresolved rows stay in order but do not consume visible offsets. */
        const int64_t duplicates[] { abc[0], abc[0] };
        if (db.Execute("INSERT INTO playlist_tracks (playlist_id,track_external_id,source_id,sort_order) "
                "VALUES (987657,'hidden-fixture',0,1),(987657,'unresolved',0,1)") != Okay ||
            host.append_playlist(host.context, playlist, duplicates, 2, 1) != MC_OK ||
            !orderIs("B,hidden-fixture,unresolved,A,A,X,C"))
        {
            return failure(__LINE__);
        }

        const int64_t invalid[] { x, INT64_MAX };
        if (host.append_playlist(host.context, playlist, invalid, 2, 0) == MC_OK ||
            !orderIs("B,hidden-fixture,unresolved,A,A,X,C"))
        {
            return failure(__LINE__);
        }

        /* normalize exhausted 64-bit sort keys, then append past the visible end. */
        if (db.Execute("UPDATE playlist_tracks SET sort_order=9223372036854775807 "
                "WHERE playlist_id=987657 AND track_external_id='C'") != Okay ||
            host.append_playlist(host.context, playlist, &x, 1, -1) != MC_OK ||
            host.append_playlist(host.context, playlist, abc, 1, INT32_MAX) != MC_OK ||
            !orderIs("B,hidden-fixture,unresolved,A,A,X,C,X,A"))
        {
            return failure(__LINE__);
        }
        return true;
    }

    /* cancellation releases the transport slot before the old reply arrives. */
    bool checkLibraryHostReadCancellation(musik::core::api::Context& context,
        musik::core::runtime::MessageQueue& host, const std::string& fixture)
    {
        using namespace musik::core;
        using namespace musik::core::api;

        Server server(true, {}, {}, false, true);
        auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "127.0.0.1";
        options.websocket_port = server.Port();
        options.http_port = server.Port();
        options.max_pending_queries = 1;
        RemoteSession session(options);
        std::optional<mc_result> connected;
        session.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) { connected = status; });
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        if (!wait([&] { return connected.has_value(); }) || connected != MC_OK) {
            return failure(__LINE__);
        }

        auto remoteLibrary = session.OpenLibrary();
        std::optional<mc_result> searched;
        TrackList tracks;
        remoteLibrary.OpenTrackSearch(context, {}, [&](mc_result status, TrackList result, std::string_view) {
            searched = status;
            tracks = std::move(result);
        });
        if (!wait([&] { return searched.has_value(); }) || searched != MC_OK || tracks.Size() == 0) {
            return failure(__LINE__);
        }

        /* invalidation must complete before a held reply and free the sole
        transport slot. a late response must not deliver a second callback. */
        unsigned scopeCallbacks = 0;
        searched.reset();
        remoteLibrary.OpenTrackSearch(context, { kHeldSearch }, [&](mc_result status, TrackList, std::string_view) {
            searched = status;
            ++scopeCallbacks;
        });
        auto emptyScope = mc_library_scope MC_LIBRARY_SCOPE_DEFAULT;
        auto emptySources = mc_library_source_filter MC_LIBRARY_SOURCE_FILTER_DEFAULT;
        emptyScope.sources = &emptySources;
        if (!server.WaitForHeldReply()) {
            return failure(__LINE__);
        }
        remoteLibrary.SetScope(emptyScope);
        if (!wait([&] {
                return searched.has_value();
            }) ||
            searched != MC_ERROR_CANCELLED || scopeCallbacks != 1)
        {
            return failure(__LINE__);
        }
        searched.reset();
        remoteLibrary.OpenTrackSearch(context, {}, [&](mc_result status, TrackList, std::string_view) {
            searched = status;
        });
        if (!wait([&] {
                return searched.has_value();
            }) ||
            searched != MC_OK || !server.ReleaseHeld(false) || !server.WaitForReleasedReply() ||
            context.Dispatch() != MC_OK || scopeCallbacks != 1)
        {
            return failure(__LINE__);
        }

        remoteLibrary.ClearScope();

        /* callback storage outlives both hosts, even when an assertion fails. */
        struct Outcome {
            std::mutex mutex;
            std::condition_variable changed;
            mc_result submission { MC_ERROR_INTERNAL };
            mc_result status { MC_ERROR_INTERNAL };
            std::string title;
            std::thread::id owner { std::this_thread::get_id() };
            unsigned calls { 0 };
            bool submitted { false };
            bool wrongThread { false };
        };
        Outcome cancelled;
        Outcome admitted;
        Outcome afterLateReply;

        /* use a real registered plugin so completions pass through the same
        lifecycle guard as callbacks owned by a running playback remote. */
        ffi::PluginRegistry registry(pluginTestDispatcher());
        const auto directory = musik::core::sdk::fs::pathFromUtf8(fixture).parent_path();
        if (registry.Initialize(musik::core::sdk::fs::pathToUtf8(directory)) != MC_OK) {
            return failure(__LINE__);
        }
        const auto factory = registry.Find<mc_playback_remote_factory>("org.musikcube.test.playback-remote-peer");
        if (!factory) {
            return failure(__LINE__);
        }
        const auto& local = context.Get()->defaultLocalLibrary->Service();
        plugin::PluginLibraryService first(*context.Get(), local, factory);
        plugin::PluginLibraryService second(*context.Get(), local, factory);
        auto firstServices = mc_plugin_services MC_PLUGIN_SERVICES_DEFAULT;
        auto secondServices = mc_plugin_services MC_PLUGIN_SERVICES_DEFAULT;
        firstServices.library = &first.Api();
        secondServices.library = &second.Api();

        /* direct plugin lookups must still see hidden tracks, while searches stay filtered. */
        const auto localLibrary = std::dynamic_pointer_cast<library::LocalLibraryService>(local);
        db::Connection fixtureDb;
        if (!localLibrary || fixtureDb.Open(localLibrary->GetDatabaseFilename()) != db::Okay ||
            fixtureDb.Execute("INSERT INTO tracks (id, title, external_id, visible) "
                "VALUES (987654, 'Hidden fixture', 'hidden-fixture', 0)") != db::Okay ||
            fixtureDb.Execute("INSERT INTO playlist_tracks (playlist_id, track_external_id, source_id, sort_order) "
                "VALUES (987654, 'hidden-fixture', 0, 0)") != db::Okay)
        {
            return failure(__LINE__);
        }
        const auto& hiddenHost = first.Api();
        /* rejected replacement must neither report success nor rename the
        source-owned playlist after its contents fail validation. */
        if (fixtureDb.Execute("INSERT INTO playlists (id, name, source_id) VALUES (987655, 'Keep title', 7)") !=
            db::Okay)
        {
            return failure(__LINE__);
        }
        const int64_t mismatchedId = 987654;
        int64_t savedId = -1;
        if (hiddenHost.save_playlist(hiddenHost.context, 987655, { "Wrong title", 11 }, &mismatchedId, 1, &savedId) !=
                MC_ERROR_INVALID_ARGUMENT ||
            savedId != 0 ||
            hiddenHost.rename_playlist(hiddenHost.context, 987656, { "Missing", 7 }) != MC_ERROR_NOT_FOUND ||
            hiddenHost.delete_playlist(hiddenHost.context, 987656) != MC_ERROR_NOT_FOUND)
        {
            return failure(__LINE__);
        }
        {
            db::Statement unchanged("SELECT name FROM playlists WHERE id=987655", fixtureDb);
            if (unchanged.Step() != db::Row || std::string(unchanged.ColumnText(0)) != "Keep title") {
                return failure(__LINE__);
            }
        }
        if (!checkPlaylistInsertion(hiddenHost, fixtureDb)) {
            return failure(__LINE__);
        }
        const mc_string_view externalId { "hidden-fixture", 14 };
        const char* titleField = MC_TRACK_FIELD_TITLE;
        auto hiddenRange = mc_track_range MC_TRACK_RANGE_DEFAULT;
        hiddenRange.fields = &titleField;
        hiddenRange.field_count = 1;
        hiddenRange.limit = 1;
        const auto readsHidden = [&](mc_track_list* tracks) {
            mc_track_page* page = nullptr;
            const auto status = hiddenHost.read_tracks(hiddenHost.context, tracks, &hiddenRange, &page);
            mc_track_list_destroy(&tracks);
            const auto title = page ? mc_track_page_get_string(page, 0, 0) : mc_string_view {};
            const bool found = status == MC_OK && title.length == 14 &&
                std::string_view(title.data, title.length) == "Hidden fixture";
            mc_track_page_destroy(&page);
            return found;
        };
        auto sources = mc_library_source_filter MC_LIBRARY_SOURCE_FILTER_DEFAULT;
        auto scope = mc_library_scope MC_LIBRARY_SCOPE_DEFAULT;
        scope.sources = &sources;
        mc_track_list* hiddenRaw = nullptr;
        if (hiddenHost.tracks_by_external_ids(hiddenHost.context, &scope, &externalId, 1, &hiddenRaw) != MC_OK ||
            !hiddenRaw || !readsHidden(hiddenRaw))
        {
            return failure(__LINE__);
        }
        const int64_t hiddenId = 987654;
        hiddenRaw = nullptr;
        if (hiddenHost.tracks_by_ids(hiddenHost.context, &scope, &hiddenId, 1, &hiddenRaw) != MC_OK ||
            !hiddenRaw || !readsHidden(hiddenRaw))
        {
            return failure(__LINE__);
        }
        auto search = mc_track_search MC_TRACK_SEARCH_DEFAULT;
        mc_track_list* scoped = nullptr;
        if (hiddenHost.search_tracks(hiddenHost.context, &scope, &search, -1, 0, &scoped) != MC_OK ||
            !scoped || mc_track_list_get_count(scoped) != 0)
        {
            return failure(__LINE__);
        }
        mc_track_list_destroy(&scoped);
        if (hiddenHost.search_tracks(hiddenHost.context, nullptr, &search, -1, 0, &scoped) != MC_OK ||
            !scoped || !mc_track_list_get_count(scoped))
        {
            return failure(__LINE__);
        }
        mc_track_list_destroy(&scoped);
        search.filter.track_filter = "Hidden fixture";
        mc_track_list* searchResult = nullptr;
        if (hiddenHost.search_tracks(hiddenHost.context, nullptr, &search, -1, 0, &searchResult) != MC_OK ||
            !searchResult || mc_track_list_get_count(searchResult) != 0)
        {
            mc_track_list_destroy(&searchResult);
            return failure(__LINE__);
        }
        mc_track_list_destroy(&searchResult);

        /* invalid shared filters must be rejected before any library query runs. */
        host.Dispatch();
        unsigned submittedSearches = 0;
        auto searchObserver = localLibrary->QueryCompleted.Subscribe([&](db::IQuery* query) {
            submittedSearches += query->Name() == library::query::SearchTrackListQuery::kQueryName;
        });
        sources.count = 1;
        if (hiddenHost.search_tracks(hiddenHost.context, &scope, &search, -1, 0, &searchResult) !=
                MC_ERROR_INVALID_ARGUMENT || searchResult)
        {
            return failure(__LINE__);
        }
        mc_category_selection invalidSelection {
            .field = "artist",
            .key = -1,
        };
        search.filter.selections = &invalidSelection;
        search.filter.selection_count = 1;
        if (hiddenHost.search_tracks(hiddenHost.context, nullptr, &search, -1, 0, &searchResult) != MC_ERROR_INVALID_ARGUMENT ||
            searchResult)
        {
            return failure(__LINE__);
        }
        invalidSelection.key = 0;
        invalidSelection.field = nullptr;
        if (hiddenHost.search_tracks(hiddenHost.context, nullptr, &search, -1, 0, &searchResult) != MC_ERROR_INVALID_ARGUMENT ||
            searchResult)
        {
            return failure(__LINE__);
        }
        host.Dispatch();
        if (submittedSearches) return failure(__LINE__);
        searchObserver.Reset();

        /* identical artwork IDs in different libraries must not silently use
        the host's local library for a remote track. */
        const auto thumbnailDir = std::filesystem::path(localLibrary->GetLibraryDirectory()) / "thumbs";
        std::filesystem::create_directories(thumbnailDir);
        {
            std::ofstream image(thumbnailDir / "987654.jpg", std::ios::binary);
            image << "local artwork";
            if (!image) {
                return failure(__LINE__);
            }
        }
        mc_track_list* sameIdFromPeer = nullptr;
        if (mc_library_make_track_list(remoteLibrary.Get(), &hiddenId, 1, &sameIdFromPeer) != MC_OK) {
            return failure(__LINE__);
        }
        const int64_t* resolvedIds = nullptr;
        size_t resolvedCount = 0;
        const auto resolution = hiddenHost.get_track_ids(hiddenHost.context, sameIdFromPeer, &resolvedIds, &resolvedCount);
        mc_track_list_destroy(&sameIdFromPeer);
        if (resolution != MC_ERROR_NOT_FOUND || resolvedIds || resolvedCount) {
            return failure(__LINE__);
        }
        hiddenRaw = nullptr;
        mc_track_ref* hiddenTrack = nullptr;
        mc_library* localLibraryHandle = nullptr;
        if (hiddenHost.tracks_by_ids(hiddenHost.context, nullptr, &hiddenId, 1, &hiddenRaw) != MC_OK ||
            mc_track_list_get_ref(hiddenRaw, 0, &hiddenTrack) != MC_OK ||
            mc_track_ref_get_library(hiddenTrack, &localLibraryHandle) != MC_OK ||
            hiddenHost.get_track_ids(hiddenHost.context, hiddenRaw, &resolvedIds, &resolvedCount) != MC_OK ||
            resolvedCount != 1 || resolvedIds[0] != hiddenId ||
            hiddenHost.get_track_id(hiddenHost.context, hiddenTrack) != hiddenId)
        {
            return failure(__LINE__);
        }
        mc_track_list_destroy(&hiddenRaw);
        mc_track_ref_destroy(&hiddenTrack);
        struct Artwork { std::string bytes; unsigned callbacks = 0; };
        const auto receiveArtwork = [](mc_result status, mc_byte_view bytes, const mc_error*, void* user) {
            auto& output = *static_cast<Artwork*>(user);
            if (status == MC_OK) {
                output.bytes.assign(reinterpret_cast<const char*>(bytes.data), bytes.length);
            }
            ++output.callbacks;
        };
        remoteLibrary.SelectSources({});
        if (mc_library_set_scope(localLibraryHandle, &emptyScope) != MC_OK) {
            return failure(__LINE__);
        }
        Artwork localArtwork;
        auto localRead = std::async(std::launch::async, [&] {
            return hiddenHost.read_library_thumbnail(hiddenHost.context, localLibraryHandle, hiddenId,
                receiveArtwork, &localArtwork);
        });
        if (localRead.wait_for(std::chrono::seconds(5)) != std::future_status::ready || localRead.get() != MC_OK ||
            localArtwork.callbacks != 1 || localArtwork.bytes != "local artwork")
        {
            return failure(__LINE__);
        }
        Artwork remoteArtwork;
        auto remoteRead = std::async(std::launch::async, [&] {
            return hiddenHost.read_library_thumbnail(hiddenHost.context, remoteLibrary.Get(), hiddenId,
                receiveArtwork, &remoteArtwork);
        });
        if (remoteRead.wait_for(std::chrono::seconds(5)) != std::future_status::ready || remoteRead.get() != MC_OK ||
            remoteArtwork.callbacks != 1 || remoteArtwork.bytes != "remote artwork")
        {
            return failure(__LINE__);
        }
        Artwork shortArtwork;
        auto shortRead = std::async(std::launch::async, [&] {
            return hiddenHost.read_library_thumbnail(hiddenHost.context, remoteLibrary.Get(), 987657,
                receiveArtwork, &shortArtwork);
        });
        if (shortRead.wait_for(std::chrono::seconds(5)) != std::future_status::ready || shortRead.get() != MC_ERROR_IO ||
            shortArtwork.callbacks != 0)
        {
            return failure(__LINE__);
        }
        plugin::PluginLibraryService interrupted(*context.Get(), local, factory);
        Artwork interruptedArtwork;
        auto pendingArtwork = std::async(std::launch::async, [&] {
            return interrupted.Api().read_library_thumbnail(interrupted.Api().context,
                remoteLibrary.Get(), 987655, receiveArtwork, &interruptedArtwork);
        });
        if (!server.WaitForArtworkRequest()) {
            return failure(__LINE__);
        }
        interrupted.CancelReads();
        if (pendingArtwork.wait_for(std::chrono::seconds(5)) != std::future_status::ready ||
            pendingArtwork.get() != MC_ERROR_CANCELLED || interruptedArtwork.callbacks != 0)
        {
            return failure(__LINE__);
        }
        plugin::PluginLibraryService stopped(*context.Get(), local, factory);
        stopped.CancelReads();
        if (stopped.Api().read_library_thumbnail(stopped.Api().context, localLibraryHandle, hiddenId,
            receiveArtwork, &localArtwork) != MC_ERROR_CANCELLED || localArtwork.callbacks != 1)
        {
            return failure(__LINE__);
        }
        mc_library_destroy(&localLibraryHandle);

        /* duplicate and absent playlist entries must count only rows actually removed. */
        const mc_library_playlist_entry_key entries[] {
            { .external_id = externalId, .position = 0 },
            { .external_id = externalId, .position = 0 },
        };
        size_t removed = 0;
        if (hiddenHost.remove_playlist_entries(hiddenHost.context, 987654, entries, 2, &removed) != MC_OK ||
            removed != 1 ||
            hiddenHost.remove_playlist_entries(hiddenHost.context, 987654, entries, 1, &removed) != MC_OK || removed != 0)
        {
            return failure(__LINE__);
        }
        if (fixtureDb.Execute("DELETE FROM tracks WHERE id=987654") != db::Okay) {
            return failure(__LINE__);
        }

        /* only registered queries run; malformed input and forged SQL never reach the database. */
        const auto& localHost = first.Api();
        std::string response;
        unsigned callbacks = 0;
        struct QueryReply {
            std::string* text;
            unsigned* callbacks;
        } reply { &response, &callbacks };
        const auto receive = [](void* data, mc_string_view text) {
            auto& result = *static_cast<QueryReply*>(data);
            result.text->assign(text.data, text.length);
            ++*result.callbacks;
        };
        const auto invoke = [&](std::string_view input) {
            return localHost.run_query(localHost.context, { input.data(), input.size() }, receive, &reply);
        };
        if (invoke(R"({"name":"AllCategoriesQuery","options":null})") != MC_OK || callbacks != 1 ||
            nlohmann::json::parse(response, nullptr, false).is_discarded())
        {
            return failure(__LINE__);
        }
        const auto encoded = library::query::AllCategoriesQuery().SerializeQuery();
        if (nlohmann::json::parse(encoded).at("options") != nlohmann::json::object()) {
            return failure(__LINE__);
        }
        /* invalid operation values must be rejected before constructing a query. */
        if (invoke(R"({"name":"TrackMetadataQuery","options":{"type":999,"track":{"id":1}}})") !=
                MC_ERROR_INVALID_ARGUMENT ||
            invoke(R"({"name":"SavePlaylistQuery","options":{"op":999,"playlistName":"x","categoryType":"","playlistId":1,"categoryId":0,"tracks":null}})") !=
                MC_ERROR_INVALID_ARGUMENT || callbacks != 1)
        {
            return failure(__LINE__);
        }
        const std::string invalid[] {
            R"({"name":"AllCategoriesQuery","options":[]})",
            R"({"name":"SourceListQuery","options":null})",
            R"({"name":"ListPlaylistsQuery","options":{}})",
            "SELECT * FROM tracks",
            R"({"name":"SQL","options":{"sql":"SELECT * FROM tracks"}})",
            R"({"name":"CategoryTrackListQuery","options":{"filter":"","sortType":999,"regularPredicateList":[],"extendedPredicateList":[]}})",
            R"({"name":"SearchTrackListQuery","options":{"filter":"","sortType":999}})",
            R"({"name":"CategoryTrackListQuery","options":{"filter":"","sortType":0,"regularPredicateList":[["id) OR 1=1 --",1]],"extendedPredicateList":[]}})",
            R"({"name":"CategoryListQuery","options":{"trackField":"evil","outputType":1,"regularPredicateList":[],"extendedPredicateList":[]}})",
        };
        for (const auto& input : invalid) {
            const auto status = invoke(input);
            if ((status != MC_ERROR_INVALID_ARGUMENT && status != MC_ERROR_UNSUPPORTED) || callbacks != 1) {
                return failure(__LINE__);
            }
        }
        if (invoke(R"({"name":"CategoryListQuery","options":{"trackField":"genre","outputType":1}})") != MC_OK ||
            callbacks != 2 ||
            invoke(R"({"name":"CategoryListQuery","options":{"trackField":"genre","outputType":3}})") !=
                MC_ERROR_INVALID_ARGUMENT ||
            callbacks != 2)
        {
            return failure(__LINE__);
        }
        const char* field = MC_TRACK_FIELD_TITLE;
        auto range = mc_track_range MC_TRACK_RANGE_DEFAULT;
        range.limit = 1;
        range.fields = &field;
        range.field_count = 1;

        const auto complete = [](mc_result status, mc_track_page* page, const mc_error*, void* data) {
            auto& outcome = *static_cast<Outcome*>(data);
            std::string title;
            if (status == MC_OK && page && mc_track_page_get_count(page)) {
                const auto value = mc_track_page_get_string(page, 0, 0);
                title.assign(value.data ? value.data : "", value.length);
            }
            mc_track_page_destroy(&page);
            std::lock_guard lock(outcome.mutex);
            outcome.status = status;
            outcome.title = std::move(title);
            outcome.wrongThread |= std::this_thread::get_id() != outcome.owner;
            ++outcome.calls;
            outcome.changed.notify_all();
        };
        const auto submit = [&](const mc_plugin_services& services, Outcome& outcome) {
            const auto& api = *services.library;
            const auto status = api.read_tracks_async(api.context, tracks.Get(), &range, complete, &outcome);
            std::lock_guard lock(outcome.mutex);
            outcome.submission = status;
            outcome.submitted = true;
            outcome.changed.notify_all();
        };
        const auto awaitSubmission = [](Outcome& outcome) {
            std::unique_lock lock(outcome.mutex);
            return outcome.changed.wait_for(lock, std::chrono::seconds(5), [&] { return outcome.submitted; });
        };
        const auto completed = [&](Outcome& outcome) {
            return wait([&] {
                std::lock_guard lock(outcome.mutex);
                return outcome.calls != 0;
            });
        };

        /* accepted requests are settled before the remote can be destroyed. */
        std::thread firstWorker(submit, std::cref(firstServices), std::ref(cancelled));
        const bool held = server.WaitForHeldReply();
        const bool firstSubmitted = awaitSubmission(cancelled);
        if (!held || !firstSubmitted) {
            first.CancelReads();
            session.Disconnect();
        }
        firstWorker.join();
        if (!held || !firstSubmitted || cancelled.submission != MC_OK) {
            if (held) {
                server.ReleaseHeld(false);
            }
            return failure(__LINE__);
        }
        first.CancelReads();
        {
            std::lock_guard lock(cancelled.mutex);
            if (cancelled.calls != 1 || cancelled.status != MC_ERROR_CANCELLED || cancelled.wrongThread) {
                server.ReleaseHeld(false);
                return failure(__LINE__);
            }
        }

        /* a different host shares this session's one-slot transport. */
        std::thread secondWorker(submit, std::cref(secondServices), std::ref(admitted));
        const bool secondSubmitted = awaitSubmission(admitted);
        if (!secondSubmitted) {
            second.CancelReads();
        }
        secondWorker.join();
        if (!secondSubmitted || admitted.submission != MC_OK || !completed(admitted) ||
            admitted.calls != 1 || admitted.status != MC_OK || admitted.title != "Origin" || admitted.wrongThread)
        {
            second.CancelReads();
            server.ReleaseHeld(false);
            return failure(__LINE__);
        }

        /* a successful read after the late reply proves it did not poison the
        connection or invoke the canceled request a second time. */
        if (!server.ReleaseHeld(false) || !server.WaitForReleasedReply()) {
            return failure(__LINE__);
        }
        std::thread thirdWorker(submit, std::cref(secondServices), std::ref(afterLateReply));
        const bool thirdSubmitted = awaitSubmission(afterLateReply);
        if (!thirdSubmitted) {
            second.CancelReads();
        }
        thirdWorker.join();
        if (!thirdSubmitted || afterLateReply.submission != MC_OK || !completed(afterLateReply) ||
            afterLateReply.calls != 1 || afterLateReply.status != MC_OK ||
            afterLateReply.title != "Origin" || afterLateReply.wrongThread || cancelled.calls != 1)
        {
            second.CancelReads();
            return failure(__LINE__);
        }
        return session.Disconnect() == MC_OK;
    }

    nlohmann::json playerOverview(double volume, bool playing, bool muted) {
        return {
            { "playback_state", playing ? "playing" : "paused" },
            { "repeat_mode", "none" }, { "playing_current_time", 0 }, { "playing_duration", 12 },
            { "volume", volume }, { "stream_state", 0 }, { "has_replay_gain", false },
            { "shuffled", false }, { "muted", muted }, { "queue_version", 1 }, { "track_count", 0 },
            { "play_queue_position", -1 }, { "current_queue_index", -1 }, { "queue_uses_server_library", true },
        };
    }

    Server::PlaybackScript observingPlayer(double volume, std::atomic<unsigned>& commands) {
        using Json = nlohmann::json;
        return [volume, &commands](const Json& request, Json reply, const Server::Reply& send, const Server::Reply&) {
            if (request.at("name") == "next") {
                ++commands;
                reply["type"] = "broadcast";
                reply["name"] = "playback_overview_changed";
            }
            else if (request.at("name") != "get_playback_overview") {
                return;
            }
            reply["options"] = playerOverview(volume, commands != 0, false);
            reply["options"]["playing_current_time"] = commands.load();
            send(reply);
        };
    }

#ifdef MUSIKCUBE_TEST_TUI_LIBRARIES
    bool checkLibraryFile(musik::core::api::Context& context, const std::filesystem::path& file) {
        using namespace musik::cube;
        std::filesystem::create_directories(file.parent_path());
        if (std::filesystem::exists(file)) {
            return failure(__LINE__);
        }
        auto saved = LibrarySettings::Read();
        uint64_t revision = 0;
        auto remember = [](void* data, const mc_library_settings* settings) {
            *static_cast<uint64_t*>(data) = settings->revision;
        };
        if (mc_library_settings_read(remember, &revision) != MC_OK) {
            return failure(__LINE__);
        }
        mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "home.local";
        mc_saved_remote_library rows[] {
            { .id = 1, .name = "home", .options = &options },
            { .id = 2, .name = "studio", .options = nullptr },
        };
        const int32_t order[] { 0, 1, 2 };
        mc_library_settings invalidSettings {
            .servers = rows,
            .server_count = 2,
            .tabs = order,
            .tab_count = 3,
            .revision = revision,
        };
        if (mc_library_settings_save(&invalidSettings) != MC_ERROR_INVALID_ARGUMENT ||
            invalidSettings.revision != revision || std::filesystem::exists(file))
        {
            return failure(__LINE__);
        }
        invalidSettings.server_count = SIZE_MAX;
        if (mc_library_settings_save(&invalidSettings) != MC_ERROR_INVALID_ARGUMENT) {
            return failure(__LINE__);
        }
        saved.remotes.push_back({
            .id = 1,
            .name = "A",
            .host = "a",
            .password = "fixture-secret",
        });
        if (saved.Save() != MC_OK) {
            return failure(__LINE__);
        }
#ifdef _WIN32
        /* a reader must not block atomic replacement on Windows. */
        {
            std::binary_semaphore started(0);
            bool readFailed = false;
            if (mc_library_settings_read(remember, &revision) != MC_OK) {
                return failure(__LINE__);
            }
            std::jthread reader([&](std::stop_token stop) {
                started.release();
                while (!stop.stop_requested()) {
                    uint64_t current = 0;
                    if (mc_library_settings_read(remember, &current) != MC_OK || current != revision) {
                        readFailed = true;
                        return;
                    }
                }
            });
            started.acquire();
            for (int i = 0; i < 32; ++i) {
                if (saved.Save() != MC_OK) {
                    return failure(__LINE__);
                }
            }
            reader.request_stop();
            reader.join();
            if (readFailed) {
                return failure(__LINE__);
            }
        }
        const auto disk = nlohmann::json::parse(std::ifstream(file));
        if (!disk.contains("dpapi") || disk.dump().find("fixture-secret") != std::string::npos) {
            return failure(__LINE__);
        }
#else
        if ((std::filesystem::status(file).permissions() & std::filesystem::perms::all) !=
            (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write))
        {
            return failure(__LINE__);
        }
#endif
        auto other = LibrarySettings::Read();
        if (other.remotes.front().password != "fixture-secret") {
            return failure(__LINE__);
        }
        other.remotes.front().name = "Edited";
        if (other.Save() != MC_OK || saved.Save() != MC_ERROR_STALE_SNAPSHOT) {
            return failure(__LINE__);
        }
        auto fresh = LibrarySettings::Read();
        other.remotes.clear();
        if (other.Save() != MC_OK || fresh.Save() != MC_ERROR_STALE_SNAPSHOT ||
            !LibrarySettings::Read().remotes.empty())
        {
            return failure(__LINE__);
        }
        const SavedRemoteLibrary added {
            .name = "New",
            .host = "new.local",
        };
        for (const auto* invalid : { "[", "{}",
                 R"({"servers":[{"id":1,"host":"a","audio_port":4294967297}],"tabs":[0],"selected":0})",
                 R"({"servers":[{"id":1,"host":"a"},{"id":1,"host":"b"}],"tabs":[0],"selected":0})",
                 R"({"servers":[{"id":1,"host":"a"}],"tabs":[0],"selected":1})" })
        {
            std::ofstream(file) << invalid;
            LibraryConnections broken(context, [](bool) {
            });
            if (broken.Restore() != MC_ERROR_INVALID_ARGUMENT || broken.Save(added) == MC_OK ||
                !broken.Remotes().empty())
            {
                return failure(__LINE__);
            }
            std::ifstream input(file);
            std::string line;
            if (!std::getline(input, line) || line != invalid) {
                return failure(__LINE__);
            }
        }
        /* editing a remote library leaves egui's selected daemon alone. */
        std::ofstream(file) << R"({"servers":[{"id":7,"host":"","connect_local":true},{"id":8,"host":"other"}],)"
                               R"("tabs":[0,7,8],"selected":7})";
        auto native = LibrarySettings::Read();
        native.remotes.back().name = "Office";
        if (native.selected != 7 || !native.remotes.front().connectLocal || native.Save() != MC_OK ||
            LibrarySettings::Read().selected != 7)
        {
            return failure(__LINE__);
        }
        std::filesystem::remove(file);
        return true;
    }

    bool checkTuiLibraries() {
        using namespace musik::core::api;
        using namespace musik::cube;
        using Json = nlohmann::json;
        constexpr int64_t categoryId = 9007199254740993LL; /* the first integer above 2^53 */

        std::atomic<unsigned> commands = 0;
        std::atomic<unsigned> attempts = 0;
        Server studio(observingPlayer(0.25, commands), [&] {
            ++attempts;
            return true;
        });
        Server home(observingPlayer(0.75, commands));
        home.UseTestUuid(true);

        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        Context context(options);
        Settings prefs(MC_SETTINGS_APPLICATION);
        prefs.SetBool(musik::appprefs::keys::RemoteLibraryConnectLocal, false);
        const auto directory = musik::core::sdk::fs::pathFromUtf8(musik::core::GetDataDirectory());
        const auto file = directory / "libraries.json";
        const auto layouts = directory / "library-session-layouts.json";
        if (!checkLibraryFile(context, file)) {
            return failure(__LINE__);
        }
        {
            LibraryConnections initial(context, [](bool) {
            });
            if (initial.Restore() != MC_OK || !initial.Remotes().empty()) {
                return failure(__LINE__);
            }
            auto local = initial.OpenLayoutSettings();
            if (!local || local->view != LayoutSettings::View::Browse || local->browse.categoryId != -1) {
                return failure(__LINE__);
            }
            local->browse = {
                .categoryType = "artist",
                .categoryId = categoryId,
                .filterVisible = true,
                .filter = "local filter",
            };
            std::ofstream(layouts) << R"({"other":{"0":{"db":{"view":"tracks"}}}})";
            if (local->Save() != MC_OK || std::filesystem::exists(file) ||
                Json::parse(std::ifstream(layouts)).at("other").at("0").at("db").at("view") != "tracks" ||
                std::filesystem::exists(directory / "apps"))
            {
                return failure(__LINE__);
            }
            local.reset();
            const LayoutSettings other({}, DefaultLocalLibrary, "another-database");
            if (!other.browse.filter.empty() || other.browse.categoryId != -1) {
                return failure(__LINE__);
            }
            const auto restored = initial.OpenLayoutSettings();
            if (!restored || restored->browse.categoryType != "artist" || restored->browse.categoryId != categoryId ||
                !restored->browse.filterVisible || restored->browse.filter != "local filter")
            {
                return failure(__LINE__);
            }
        }

        {
            LibraryConnections localTabs(context, [](bool) {});
            if (localTabs.Restore() != MC_OK) {
                return failure(__LINE__);
            }
            auto draft = localTabs.EditLibraries();
            auto studio = draft.NewLocal("Local studio");
            draft.locals.push_back(studio);
            draft.SetOpen(studio.id, true);
            if (localTabs.SaveLocalLibraries(draft, {}).status != MC_OK || localTabs.Select(studio.id) != MC_OK ||
                !localTabs.Ready() || context.GetLibrary()->SameLibrary(context.GetDefaultLocalLibrary()))
            {
                return failure(__LINE__);
            }
            /* only the final visibility should affect the selected library. */
            draft = localTabs.EditLibraries();
            draft.SetOpen(studio.id, false);
            draft.SetOpen(studio.id, true);
            if (localTabs.SaveLocalLibraries(draft, {}).status != MC_OK || localTabs.Active() != studio.id ||
                LibrarySettings::Read().selected != studio.id)
            {
                return failure(__LINE__);
            }
#ifndef _WIN32
            /* two different paths can still lead to the same open database. */
            const auto alias = directory / "local-alias";
            std::filesystem::create_directory_symlink(musik::core::sdk::fs::pathFromUtf8(studio.directory), alias);
            auto invalid = draft;
            auto duplicate = invalid.NewLocal("Alias");
            duplicate.directory = musik::core::sdk::fs::pathToUtf8(alias);
            invalid.locals.push_back(duplicate);
            invalid.SetOpen(duplicate.id, true);
            if (localTabs.SaveLocalLibraries(invalid, {}).status != MC_ERROR_INVALID_ARGUMENT ||
                LibrarySettings::Read().locals.size() != 1 || localTabs.Active() != studio.id)
            {
                return failure(__LINE__);
            }
#endif
            /* a busy database cannot undo the settings file. retry with the updated draft. */
            musik::core::db::Connection lock;
            if (lock.Open(studio.directory + "/musik.db") != musik::core::db::Okay ||
                lock.Execute("BEGIN IMMEDIATE") != musik::core::db::Okay)
            {
                return failure(__LINE__);
            }
            draft.locals.front().name = "Edited studio";
            const LibraryConnections::MusicPaths paths { { studio.id, { studio.directory } } };
            const auto partial = localTabs.SaveLocalLibraries(draft, paths);
            if (lock.Execute("ROLLBACK") != musik::core::db::Okay || partial.status != MC_ERROR_BUSY ||
                partial.failedPaths != studio.id || !localTabs.LocalPaths(studio.id).empty() ||
                LibrarySettings::Read().locals.front().name != "Edited studio")
            {
                return failure(__LINE__);
            }

            /* a conflicting edit must identify the library whose paths need reloading. */
            const auto otherRoot = studio.directory + "/other/";
            musik::core::db::Statement add("INSERT INTO paths(path) VALUES(?)", lock);
            add.BindText(0, otherRoot);
            if (add.Step() != musik::core::db::Done) {
                return failure(__LINE__);
            }
            const auto stale = localTabs.SaveLocalLibraries(draft, paths);
            if (stale.status != MC_ERROR_STALE_SNAPSHOT || stale.failedPaths != studio.id ||
                localTabs.LocalPaths(studio.id) != std::vector<std::string> { otherRoot })
            {
                return failure(__LINE__);
            }

            /* the context retains the writer after the tab is forgotten. block a scan
            at startup to prove that removal cancels it before releasing the view. */
            auto view = context.GetLibrary();
            auto* indexer = view->Get()->instance->Service()->Indexer();
            std::binary_semaphore started(0), resume(0);
            std::promise<mc_indexer_event_type> terminal;
            auto gate = indexer->Events.Subscribe([&](const mc_indexer_event& event) {
                if (event.type == MC_INDEXER_STARTED) {
                    started.release();
                    resume.acquire();
                }
                else if (event.type != MC_INDEXER_PROGRESS) {
                    terminal.set_value(event.type);
                }
            });
            if (localTabs.SaveLocalLibraries(draft, paths).status != MC_OK) {
                return failure(__LINE__);
            }
            started.acquire();
            draft.SetOpen(studio.id, false);
            draft.locals.clear();
            const auto saved = localTabs.SaveLocalLibraries(draft, {});
            resume.release();
            if (terminal.get_future().get() != MC_INDEXER_CANCELLED || saved.status != MC_OK ||
                localTabs.Active() != DefaultLocalLibrary ||
                !context.GetLibrary()->SameLibrary(context.GetDefaultLocalLibrary()))
            {
                return failure(__LINE__);
            }
        }
        auto savedLibraries = LibrarySettings::Read();
        savedLibraries.remotes.push_back({
            .id = 1,
            .name = "Studio",
            .host = "127.0.0.1",
            .password = "test password",
            .websocketPort = studio.Port(),
            .controlPlayback = true,
        });
        savedLibraries.SetOpen(savedLibraries.remotes.front().id, true);
        if (savedLibraries.Save() != MC_OK) {
            return failure(__LINE__);
        }
        unsigned refreshes = 0;
        unsigned tabUpdates = 0;
        LibraryConnections tabs(context, [&](bool libraryChanged) {
            if (libraryChanged) {
                ++refreshes;
            }
            else {
                ++tabUpdates;
            }
        });
        /* hold the saved server's login while local stays selected. */
        studio.HoldNextReply();
        if (tabs.Restore() != MC_OK || tabs.Remotes().size() != 1 || !tabs.Remotes()[0].controlPlayback ||
            tabs.Remotes()[0].password != "test password" || tabs.Active() != DefaultLocalLibrary ||
            !tabs.IsOpen(tabs.Remotes()[0].id) || !studio.WaitForHeldReply())
        {
            return failure(__LINE__);
        }

        const auto first = tabs.Remotes()[0].id;
        SavedRemoteLibrary remote {
            .name = "home",
            .host = "127.0.0.1",
            .websocketPort = home.Port(),
        };
        auto invalid = remote;
        invalid.name = "two\nlines";
        if (tabs.Save(invalid) != MC_ERROR_INVALID_ARGUMENT || !tabs.Ready()) {
            return failure(__LINE__);
        }
        invalid = remote;
        invalid.websocketPort = UINT16_MAX + 1;
        if (tabs.Save(invalid) != MC_ERROR_INVALID_ARGUMENT || tabs.WouldReopenLibrary(remote) ||
            tabs.Save(remote) != MC_OK || tabs.Save(remote) != MC_ERROR_INVALID_ARGUMENT ||
            tabs.Remotes().size() != 2 || !tabs.IsOpen(tabs.Remotes()[1].id) || tabs.Active() != DefaultLocalLibrary ||
            !tabs.Ready() || refreshes || attempts != 1)
        {
            return failure(__LINE__);
        }

        /* keep the first login pending while the user chooses a different library. */
        const auto second = tabs.Remotes()[1].id;
        if (tabs.Select(first) != MC_OK || !tabs.Connecting() || tabs.OpenLayoutSettings() ||
            tabs.CanControlPlayback() || tabs.Select(first) != MC_OK || tabs.Select(second) != MC_OK)
        {
            return failure(__LINE__);
        }
        const auto wait = [&] {
            while (tabs.Connecting()) {
                if (context.WaitAndDispatch() != MC_OK) {
                    return false;
                }
            }
            return tabs.Ready();
        };
        if (!wait() || tabs.IsConnected(first) || !tabs.IsConnected(second)) {
            return failure(__LINE__);
        }
        const auto updates = tabUpdates;
        if (!studio.ReleaseHeld(false) || !studio.WaitForReleasedReply()) {
            return failure(__LINE__);
        }
        while (!tabs.IsConnected(first)) {
            if (context.WaitAndDispatch() != MC_OK) {
                return failure(__LINE__);
            }
        }
        if (tabUpdates == updates || tabs.Active() != second ||
            context.GetPlayback().Status().destination != MC_PLAYBACK_DESTINATION_LOCAL)
        {
            return failure(__LINE__);
        }
        auto homeSettings = tabs.OpenLayoutSettings();
        if (!homeSettings) {
            return failure(__LINE__);
        }
        const auto retained = context.GetLibrary();
        const auto beforeMove = refreshes;
        if (tabs.SwapTabs(1, 2) != MC_OK || tabs.Active() != second || refreshes != beforeMove ||
            !retained->SameLibrary(*context.GetLibrary()) || !tabs.IsConnected(first) || !tabs.IsConnected(second) ||
            LibrarySettings::Read().order != std::vector<LibraryId> { DefaultLocalLibrary, second, first } ||
            tabs.SwapTabs(1, 2) != MC_OK)
        {
            return failure(__LINE__);
        }
        if (tabs.Select(first) != MC_OK || !wait() || attempts != 1 ||
            context.GetPlayback().Status().destination != MC_PLAYBACK_DESTINATION_REMOTE ||
            retained->SameLibrary(*context.GetLibrary()))
        {
            return failure(__LINE__);
        }

        /* the old view can save after the next library has become active. */
        homeSettings->browse.categoryId = categoryId;
        homeSettings->view = LayoutSettings::View::TrackSearch;
        homeSettings->trackSearch = {
            .filter = "home filter",
            .matchType = MC_TRACK_SEARCH_REGEX,
        };
        const auto studioSettings = tabs.OpenLayoutSettings();
        auto unchanged = LibrarySettings::Read();
        if (homeSettings->Save() != MC_OK || !studioSettings || !studioSettings->trackSearch.filter.empty() ||
            unchanged.Save() != MC_OK)
        {
            return failure(__LINE__);
        }
        homeSettings.reset();
        const auto entries = LibrarySettings::Read();
        const auto views = Json::parse(std::ifstream(layouts)).at("tui");
        const auto& homeView = views.at(std::to_string(second)).at("12345678-1234-4123-8123-123456789abc");
        if (entries.remotes.size() != 2 || entries.selected != first || !views.contains("0") ||
            homeView.at("LastTrackFilter") != "home filter" ||
            std::filesystem::exists(directory / "apps"))
        {
            return failure(__LINE__);
        }

        auto renamed = tabs.Remotes()[0];
        renamed.name = "studio";
        auto rerouted = renamed;
        rerouted.controlPlayback = !renamed.controlPlayback;
        auto replaced = renamed;
        replaced.host = "replacement.example.invalid";
        if (tabs.WouldReopenLibrary(renamed) || !tabs.WouldReopenLibrary(rerouted) ||
            !tabs.WouldReopenLibrary(replaced))
        {
            return failure(__LINE__);
        }
        const auto before = refreshes;
        if (tabs.Save(renamed) != MC_OK || refreshes != before || tabs.Select(second) != MC_OK || !tabs.Ready() ||
            !retained->SameLibrary(*context.GetLibrary()) || tabs.WouldReopenLibrary(replaced))
        {
            return failure(__LINE__);
        }

        const auto reopened = tabs.OpenLayoutSettings();
        if (!reopened || reopened->view != LayoutSettings::View::TrackSearch ||
            reopened->browse.categoryId != categoryId ||
            reopened->trackSearch.filter != "home filter" || reopened->trackSearch.matchType != MC_TRACK_SEARCH_REGEX ||
            !reopened->categorySearch.filter.empty() || reopened->categorySearch.matchType != MC_TRACK_SEARCH_SUBSTRING)
        {
            return failure(__LINE__);
        }

        /* deliver the cancelled login while the replacement login still waits for its reply. */
        home.HoldNextReply();
        if (tabs.Disconnect(second) != MC_OK || tabs.Ready() || !tabs.CanControlPlayback() ||
            tabs.Select(second) != MC_OK || !home.WaitForHeldReply() || tabs.Disconnect(second) != MC_OK)
        {
            return failure(__LINE__);
        }
        home.HoldNextReply();
        if (tabs.Retry() != MC_OK || !home.WaitForHeldReply(2) || context.Dispatch() != MC_OK || !tabs.Connecting() ||
            !home.ReleaseHeld(false) || !wait() || !retained->SameLibrary(*context.GetLibrary()))
        {
            return failure(__LINE__);
        }

        /* changing an inactive connection should replace only that session. */
        ++renamed.httpPort;
        const auto beforeEdit = refreshes;
        if (tabs.Save(renamed) != MC_OK || !tabs.IsOpen(first)) {
            return failure(__LINE__);
        }
        while (!tabs.IsConnected(first)) {
            if (context.WaitAndDispatch() != MC_OK) {
                return failure(__LINE__);
            }
        }
        if (attempts != 2 || refreshes != beforeEdit || tabs.Active() != second ||
            !retained->SameLibrary(*context.GetLibrary()) || tabs.Disconnect(first) != MC_OK)
        {
            return failure(__LINE__);
        }
        renamed.name = "offline studio";
        if (tabs.Save(renamed) != MC_OK || tabs.IsOpen(first)) {
            return failure(__LINE__);
        }
        tabs.Shutdown();

        /* a manual disconnect lasts until restart, even if another remote is selected. */
        LibraryConnections restarted(context, [](bool) {
        });
        if (restarted.Restore() != MC_OK || restarted.Active() != second || !restarted.IsOpen(first)) {
            return failure(__LINE__);
        }
        while (!restarted.IsConnected(first) || !restarted.Ready()) {
            if (context.WaitAndDispatch() != MC_OK) {
                return failure(__LINE__);
            }
        }
        if (attempts != 3 || restarted.Active() != second ||
            context.GetPlayback().Status().destination != MC_PLAYBACK_DESTINATION_LOCAL)
        {
            return failure(__LINE__);
        }

        /* hiding the active tab switches to local and stops its session. */
        auto hidden = restarted.Remotes()[1];
        if (!restarted.WouldReopenLibrary(hidden, false) || restarted.Save(hidden, false) != MC_OK ||
            restarted.Active() != DefaultLocalLibrary || !restarted.Ready() || restarted.IsOpen(second) ||
            restarted.Select(second) != MC_ERROR_NOT_FOUND || !restarted.IsConnected(first))
        {
            return failure(__LINE__);
        }
        restarted.Shutdown();
        LibraryConnections visible(context, [](bool) {
        });
        if (visible.Restore() != MC_OK || visible.Active() != DefaultLocalLibrary || !visible.HasMultipleTabs() ||
            !visible.IsOpen(first) || visible.IsOpen(second) || visible.Remotes().size() != 2 ||
            visible.TabVisible(second) || visible.Select(second) != MC_ERROR_NOT_FOUND)
        {
            return failure(__LINE__);
        }
        if (visible.Save(hidden) != MC_OK || !visible.IsOpen(second) || visible.Active() != DefaultLocalLibrary ||
            visible.Select(second) != MC_OK)
        {
            return failure(__LINE__);
        }
        while (!visible.Ready()) {
            if (context.WaitAndDispatch() != MC_OK) {
                return failure(__LINE__);
            }
        }
        auto closing = visible.OpenLayoutSettings();
        if (!closing || closing->trackSearch.filter != "home filter" || visible.Remove(second) != MC_OK ||
            visible.Active() != DefaultLocalLibrary || closing->Save() != MC_OK || visible.Remove(first) != MC_OK ||
            visible.HasMultipleTabs() || Json::parse(std::ifstream(layouts)).at("tui").contains(std::to_string(second)))
        {
            return failure(__LINE__);
        }
        visible.Shutdown();
        LibraryConnections restored(context, [&](bool) {
            ++refreshes;
        });
        if (restored.Restore() != MC_OK || !restored.Remotes().empty() ||
            !LibrarySettings::Read().remotes.empty())
        {
            return failure(__LINE__);
        }

        /* closing the app can dispatch pending completions after the UI has gone away. */
        home.HoldNextReply();
        if (restored.Save(remote) != MC_OK || restored.Select(restored.Remotes()[0].id) != MC_OK ||
            !home.WaitForHeldReply(3))
        {
            return failure(__LINE__);
        }
        /* a competing edit must not trap the user on a remote tab. */
        auto external = LibrarySettings::Read();
        external.remotes.front().name = "Changed elsewhere";
        const auto originalOrder = restored.TabOrder();
        if (external.Save() != MC_OK || restored.SwapTabs(0, 1) != MC_ERROR_STALE_SNAPSHOT ||
            restored.TabOrder() != originalOrder || restored.Select(DefaultLocalLibrary) != MC_OK ||
            restored.Active() != DefaultLocalLibrary ||
            !restored.Ready() || restored.Save(restored.Remotes().front()) != MC_ERROR_STALE_SNAPSHOT ||
            LibrarySettings::Read().remotes.front().name != "Changed elsewhere")
        {
            return failure(__LINE__);
        }
        const auto atShutdown = refreshes;
        restored.Shutdown();
        return context.Shutdown() == MC_OK && atShutdown == refreshes;
    }
#endif

    int serveTuiPlayer() {
        using Json = nlohmann::json;
        std::atomic<unsigned> removals = 0, mutes = 0, pauseToggles = 0;
        std::atomic_bool disconnected = false, allowReconnect = false;
        Server server(Server::PlaybackScript([&](const Json& request, Json reply,
            const Server::Reply& send, const Server::Reply& hold)
        {
            const auto& name = request.at("name");
            const auto& options = request.at("options");
            if (name == "query_play_queue_tracks") {
                auto values = Json::array();
                for (const auto& field : options.at("fields")) {
                    values.push_back(field == "title" ? Json::array({ "Remote fixture track" }) : Json::array());
                }
                reply["options"] = {
                    { "data", Json::array({ { { "id", 0 }, { "values", values } } }) },
                    { "fields", options.at("fields") }, { "offset", 0 }, { "total", 1 }, { "queue_version", 1 },
                };
                send(reply);
                return;
            }

            if (name == "pause_or_resume") {
                ++pauseToggles;
            }
            else if (name == "toggle_mute") {
                ++mutes;
            }
            else if (name == "remove_queue_entry" &&
                options.at("queue_version") == 1 && options.at("index") == 0)
            {
                ++removals;
                /* let the terminal observe the removed row before disconnecting this socket. */
                hold(reply);
            }
            else if (name != "get_playback_overview") {
                return;
            }
            if (name != "get_playback_overview") {
                reply["type"] = "broadcast";
                reply["name"] = "playback_overview_changed";
            }
            auto overview = playerOverview(disconnected ? 0.55 : 0.35, pauseToggles % 2 == 0, mutes && !disconnected);
            overview["queue_version"] = 1 + removals;
            overview["track_count"] = removals ? 0 : 1;
            overview["queue_uses_server_library"] = false;
            reply["options"] = std::move(overview);
            send(reply);
        }), [&] { return !disconnected || allowReconnect; });
        std::printf("%u\n", static_cast<unsigned>(server.Port()));
        std::fflush(stdout);
        std::string command;
        while (std::getline(std::cin, command)) {
            if (command == "reconnect" && disconnected && !allowReconnect.exchange(true)) {
                continue;
            }
            if (command != "disconnect" || disconnected.exchange(true) || !server.ReleaseHeld(true)) {
                return 1;
            }
        }
        return allowReconnect && pauseToggles == 1 && mutes == 1 && removals == 1 ? 0 : 1;
    }

    bool checkIsolatedContexts() {
        using namespace musik::core;
        using namespace musik::core::api;

        /* use the same ids on two independent servers so a misrouted edit
        succeeds on the wrong server and is caught by the persisted ratings. */
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        Context servers(options);
        const auto serve = [&](const std::string& directory) {
            const auto view = Library::OpenLocal(servers, directory, LibraryAccess::ReadWrite);
            auto local = std::static_pointer_cast<library::LocalLibraryService>(view.Get()->instance->Service());
            if (local->GetConnection().Execute(
                "INSERT INTO tracks(id,title) VALUES(42,'Held remote search A'),(17,'Held remote search B')") != db::Okay)
            {
                throw std::runtime_error("could not seed server library");
            }
            return local;
        };
        const auto left = serve(GetDataDirectory() + "/first-server");
        const auto right = serve(GetDataDirectory() + "/second-server");
        Server firstServer(true, left);
        Server secondServer(true, right);
        mc_remote_session_options endpoint = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        endpoint.host = "127.0.0.1";
        endpoint.websocket_port = firstServer.Port();
        RemoteSession first(endpoint);
        endpoint.websocket_port = secondServer.Port();
        endpoint.transcode_mode = MC_REMOTE_TRANSCODE_UNRECOGNIZED;
        endpoint.transcoder_format = MC_REMOTE_TRANSCODER_OPUS;
        endpoint.transcoder_bitrate_kbps = 96;
        RemoteSession second(endpoint);

        unsigned calls = 0;
        bool delivered = false;
        Context a(options);
        Context b(options);
        const auto directory = GetDataDirectory() + "/independent";
        Context local(options);
        local.SetLibrary(Library::OpenLocal(local, directory, LibraryAccess::ReadWrite));
        if (!connectSession(a, first) || !connectSession(b, second)) {
            return failure(__LINE__);
        }
        auto retained = first.OpenLibrary();
        auto previous = second.OpenLibrary();
        if (retained.GetStatus().uuid != left->Uuid() || previous.GetStatus().uuid != right->Uuid() ||
            retained.GetStatus().uuid == previous.GetStatus().uuid)
        {
            return failure(__LINE__);
        }
        /* only the second session requests a different encoding for an unknown extension. */
        const auto audioUri = [](const Library& library) {
            return library.Get()->instance->Service()->GetResourceLocator().GetTrackUri(42, "track.unknown");
        };
        if (audioUri(retained).find("?bitrate=") != std::string::npos ||
            audioUri(previous).find("/audio/id/42?bitrate=96&format=opus") == std::string::npos)
        {
            return failure(__LINE__);
        }
        a.SetLibrary(retained);
        b.SetLibrary(previous);

        const auto rate = [](Context& owner, const Library& library, uint32_t rating) {
            constexpr int64_t track = 42;
            bool saved = false;
            const auto request = library.MakeTrackList(&track, 1).Ref(0).SetRating(owner, rating,
                [&](mc_result result, std::string_view) {
                    saved = result == MC_OK;
                });
            return owner.Wait(request) == MC_OK && saved;
        };
        const auto persisted = [](library::LocalLibraryService& service, int expected) {
            db::Statement rating("SELECT rating FROM tracks WHERE id=42", service.GetConnection());
            return rating.Step() == db::Row && rating.ColumnInt32(0) == expected;
        };
        if (!rate(a, retained, 2) || !rate(b, previous, 4) || !persisted(*left, 2) || !persisted(*right, 4)) {
            return failure(__LINE__);
        }

        const int64_t id = 42;
        /* a second list from this library can display the title even after
        the list that loaded it has been released. */
        bool loaded = false;
        const auto read = previous.MakeTrackList(&id, 1).Ref(0).Read(b, { MC_TRACK_FIELD_TITLE },
            [&](mc_result result, TrackPage page, std::string_view) {
                loaded = result == MC_OK && page.Size() == 1 && page.Track(0).Title() == "Held remote search A";
            });
        if (b.Wait(read) != MC_OK || !loaded) {
            return failure(__LINE__);
        }
        const auto originalTracks = previous.MakeTrackList(&id, 1);
        const auto trackLibrary = originalTracks.Ref(0).GetLibrary();
        if (!previous.SameLibrary(trackLibrary) || !originalTracks.CachedTrack(0, { MC_TRACK_FIELD_TITLE })) {
            return failure(__LINE__);
        }
        auto alias = b.GetLibrary();
        if (!alias) {
            return failure(__LINE__);
        }
        previous.SelectSources({ 7 });
        /* the first server is still working when the other two tabs close. */
        TrackSearch search;
        search.filter.trackFilter = kHeldSearch;
        const auto pending = a.OpenTrackSearch(search, [&](mc_result result, TrackList tracks, std::string_view) {
            ++calls;
            delivered = result == MC_OK && tracks.Size() == 2;
        });
        /* the server commits this write but the connection drops before the reply.
        the client must report uncertainty exactly once, even after reconnect. */
        const auto beforeWrite = secondServer.RatingRequests();
        secondServer.HoldNextReply();
        std::vector<mc_result> written;
        originalTracks.Ref(0).SetRating(b, 5, [&](mc_result result, std::string_view) {
            written.push_back(result);
        });
        if (!firstServer.WaitForHeldReply() || local.Close() != MC_OK ||
            !secondServer.WaitForHeldReply() || !persisted(*right, 5) ||
            second.Disconnect() != MC_OK || !connectSession(b, second) || !secondServer.ReleaseHeld(false) ||
            written != std::vector<mc_result>{ MC_ERROR_OUTCOME_UNKNOWN })
        {
            return failure(__LINE__);
        }

        const auto current = b.GetLibrary();
        const auto fresh = second.OpenLibrary();
        const auto filter = alias->GetScope();
        const auto cached = originalTracks.CachedTrack(0, { MC_TRACK_FIELD_TITLE });
        if (!cached || cached->Title() != "Held remote search A" ||
            !previous.MakeTrackList(&id, 1).CachedTrack(0, { MC_TRACK_FIELD_TITLE }))
        {
            return failure(__LINE__);
        }
        if (!trackLibrary.SameLibrary(previous) || trackLibrary.GetStatus().state != MC_LIBRARY_CONNECTED ||
            !current || !previous.SameLibrary(*current) || !previous.SameLibrary(fresh) ||
            previous.GetStatus().state != MC_LIBRARY_CONNECTED || b.GetLibraryStatus().endpoint.empty() ||
            !filter.Get()->sources || filter.Get()->sources->count != 1 || filter.Get()->sources->ids[0] != 7 ||
            !current->GetScope().Get()->sources || fresh.GetScope().Get()->sources ||
            !rate(b, previous, 3) || !persisted(*right, 3) || secondServer.RatingRequests() != beforeWrite + 2)
        {
            return failure(__LINE__);
        }

        const auto rateRetained = [&](uint32_t rating) {
            mc_result status = MC_ERROR_BUSY;
            const auto write = originalTracks.Ref(0).SetRating(b, rating, [&](mc_result result, std::string_view) {
                status = result;
            });
            return b.Wait(write) == MC_OK ? status : MC_ERROR_BUSY;
        };
        if (rateRetained(2) != MC_OK || !persisted(*right, 2)) {
            return failure(__LINE__);
        }
        b.SetLibrary(trackLibrary);
        const auto selectedLibrary = b.GetLibrary();
        if (!selectedLibrary || !selectedLibrary->SameLibrary(previous) || b.GetLibraryStatus().state != MC_LIBRARY_CONNECTED) {
            return failure(__LINE__);
        }

        /* even a later return to the original UUID cannot revive a replaced library handle. */
        for (const bool replace : { true, false }) {
            secondServer.UseTestUuid(replace);
            if (second.Disconnect() != MC_OK || !connectSession(b, second) ||
                previous.GetStatus().state != MC_LIBRARY_DISCONNECTED ||
                b.GetLibraryStatus().state != MC_LIBRARY_DISCONNECTED ||
                previous.SameLibrary(second.OpenLibrary()) || rateRetained(4) != MC_ERROR_IO || !persisted(*right, 2))
            {
                return failure(__LINE__);
            }
        }
        if (calls || b.Close() != MC_OK || written.size() != 1 || !firstServer.ReleaseHeld(false) ||
            a.Wait(pending) != MC_OK || calls != 1 || !delivered)
        {
            return failure(__LINE__);
        }
        bool available = false;
        const auto next = retained.OpenTrackSearch(a, {}, [&](mc_result result, TrackList tracks, std::string_view) {
            available = result == MC_OK && tracks.Size() == 2;
        });
        return a.Wait(next) == MC_OK && available && calls == 1;
    }

    /* a fresh UUID on the same socket endpoint must retire both selected
    and pinned observers of the old database, even for identical IDs. */
    bool checkPlaylistNotifications() {
        using namespace musik::core;
        using namespace musik::core::api;
        using Json = nlohmann::json;

        Server server(Server::PlaybackScript(
            [](const Json&, Json reply, const Server::Reply& send, const Server::Reply&) {
                const auto notify = [&](Json change, Json id) {
                    send({ { "id", "event" }, { "type", "broadcast" }, { "name", "library_changed" },
                        { "options", { { "type", "playlist" }, { "change", change }, { "playlist_id", id } } } });
                };
                notify(MC_PLAYLIST_DELETED, -1);
                notify(MC_PLAYLIST_RENAMED, "7");
                notify(99, kPlaylistId);
                notify(MC_PLAYLIST_RENAMED, uint64_t { UINT64_MAX });
                notify(MC_PLAYLIST_CREATED, kPlaylistId);
                reply["options"]["raw_query_data"] = R"({"result":[]})";
                send(reply);
            }));
        runtime::MessageQueue host;
        Context context(TestHostOptions(host));
        auto endpoint = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        endpoint.host = "127.0.0.1";
        endpoint.websocket_port = server.Port();
        RemoteSession session(endpoint);
        const auto connect = [&] {
            std::optional<mc_result> status;
            session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { status = result; });
            if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && status.has_value(); })) {
                std::abort();
            }
            return status == MC_OK;
        };
        if (!connect()) {
            return failure(__LINE__);
        }
        auto old = session.OpenLibrary();
        context.SetLibrary(old);
        unsigned stale = 0;
        auto selected = context.RegisterPlaylistListener([&](const mc_playlist_event&) { ++stale; });
        auto pinned = old.RegisterPlaylistListener(context, [&](const mc_playlist_event&) { ++stale; });
        server.UseTestUuid(true);
        if (session.Disconnect() != MC_OK || !connect()) {
            return failure(__LINE__);
        }
        auto fresh = session.OpenLibrary();
        std::vector<int64_t> created;
        auto watching = fresh.RegisterPlaylistListener(context, [&](const mc_playlist_event& event) {
            created.push_back(event.type == MC_PLAYLIST_CREATED ? event.payload.playlist_id : -1);
        });
        std::optional<mc_result> result;
        fresh.ListPlaylists(context, [&](mc_result status, auto, std::string_view) { result = status; });
        if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && result.has_value(); })) {
            std::abort();
        }
        return context.Dispatch() == MC_OK && result == MC_OK && !stale &&
            created == std::vector<int64_t> { kPlaylistId };
    }

    bool checkPlaybackTraffic() {
        using namespace musik::core;
        using Remote = library::RemoteLibraryService;
        using Json = nlohmann::json;
        using Clock = net::RemotePlaybackService::Clock;

        std::atomic<unsigned> overviews = 0;
        std::atomic<unsigned> unexpected = 0;
        std::binary_semaphore marker(0);
        Server server(Server::PlaybackScript(
            [&](const Json& request, Json reply, const Server::Reply& send, const Server::Reply&) {
                const auto& name = request.at("name");
                if (name == "get_playback_overview") {
                    /* withhold the correction so subsequent ticks exercise coalescing. */
                    if (++overviews != 1) {
                        return;
                    }
                }
                else if (name == "resume" || name == "pause" || name == "stop") {
                    reply["type"] = "broadcast";
                    reply["name"] = "playback_overview_changed";
                }
                else if (name == "test_marker") {
                    marker.release();
                    return;
                }
                else {
                    ++unexpected;
                    return;
                }
                reply["options"] = playerOverview(0.5, name == "resume", false);
                if (name == "stop") {
                    reply["options"]["playback_state"] = "stopped";
                }
                send(reply);
            }));

        /* advance the playback clock independently of the socket timer. */
        static std::atomic<int> seconds = 0;
        std::counting_semaphore<> changes(0);
        auto remote = std::make_shared<Remote>(
            "Remote", nullptr, Remote::Scope::Shared,
            [&] {
                return Remote::ConnectionOptions {
                    .host = "127.0.0.1",
                    .websocketPort = server.Port(),
                };
            },
            false);
        auto playback = net::RemotePlaybackService::Open(
            remote,
            [&](mc_playback_event_type) {
                changes.release();
            },
            [] {},
            [] {
                return Clock::time_point {} + std::chrono::seconds(seconds.load());
            });
        const auto waitForState = [&](mc_playback_transport_state expected) {
            mc_playback_state state = MC_PLAYBACK_STATE_DEFAULT;
            while (playback->GetState(state) != MC_OK || state.transport_state != expected) {
                changes.acquire();
            }
        };
        const auto tick = [&](int elapsed) {
            seconds += elapsed;
            static_cast<WebSocketClient::Listener&>(*remote).OnClientKeepAliveTick();
        };
        const auto received = [&](unsigned expected) {
            /* a marker on the same socket follows every request admitted by the tick. */
            auto& client = remote->WebSocketClient();
            const auto empty = [] { return Json::object(); };
            if (client.SendRequest("test_marker", "marker", client.ConnectionVersion(), 256, empty) != MC_OK) {
                return false;
            }
            marker.acquire();
            if (overviews != expected || unexpected != 0) {
                std::fprintf(stderr, "After %ds expected %u overviews, received %u overviews and %u other requests\n",
                    seconds.load(), expected, overviews.load(), unexpected.load());
                return false;
            }
            return true;
        };

        remote->Connect();
        waitForState(MC_PLAYBACK_PAUSED);
        tick(60);
        if (!received(1) || playback->Control(MC_PLAYBACK_RESUME) != MC_OK) {
            return failure(__LINE__);
        }
        waitForState(MC_PLAYBACK_PLAYING);
        tick(4);
        if (!received(1)) {
            return failure(__LINE__);
        }
        tick(1);
        if (!received(2)) {
            return failure(__LINE__);
        }
        tick(3);
        tick(3);
        if (!received(2) || playback->Control(MC_PLAYBACK_PAUSE) != MC_OK) {
            return failure(__LINE__);
        }
        waitForState(MC_PLAYBACK_PAUSED);
        tick(60);
        if (!received(2) || playback->Control(MC_PLAYBACK_STOP) != MC_OK) {
            return failure(__LINE__);
        }
        waitForState(MC_PLAYBACK_STOPPED);
        tick(60);
        return received(2);
    }

    /* browsing a second caller-owned session leaves playback on the first server
    until the application explicitly selects remote playback again. */
    bool checkControllerSelection() {
        using namespace musik::core;
        using namespace musik::core::api;
        using Json = nlohmann::json;

        std::atomic<unsigned> firstCommands = 0, secondCommands = 0;
        std::atomic<bool> holdFirstOverview = true;
        Server firstServer{Server::PlaybackScript(
            [player = observingPlayer(0.25, firstCommands), &holdFirstOverview](
                const Json& request, Json reply, const Server::Reply& send, const Server::Reply& hold)
            {
                const bool delay = request.at("name") == "get_playback_overview" && holdFirstOverview.exchange(false);
                player(request, std::move(reply), delay ? hold : send, hold);
            })};
        Server secondServer(observingPlayer(0.75, secondCommands));
        runtime::MessageQueue host;
        Context context(TestHostOptions(host));
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "127.0.0.1";
        options.websocket_port = firstServer.Port();
        RemoteSession first(options);
        options.websocket_port = secondServer.Port();
        RemoteSession second(options);
        const auto connect = [&](RemoteSession& session) {
            std::optional<mc_result> status;
            session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { status = result; });
            return wait([&] { return status.has_value(); }) && status == MC_OK;
        };
        if (!connect(first) || !connect(second)) {
            return failure(__LINE__);
        }
        auto firstLibrary = first.OpenLibrary();
        const int64_t firstId = 1;
        auto firstTrackLibrary = firstLibrary.MakeTrackList(&firstId, 1).Ref(0).GetLibrary();
        auto secondLibrary = second.OpenLibrary();
        context.SetLibrary(firstLibrary);

        /* a failed controller startup must leave existing writers available
        when the caller retries on the same context. */
        const auto directory = ReadPath(MC_PATH_DATA) + "/controller-local";
        auto writer = Library::OpenLocal(context, directory, LibraryAccess::ReadWrite);
        try {
            ffi::ContextManagedServices controller(*context.Get());
            TestFailNextAllocation();
            controller.Start(0, nullptr, nullptr);
            return failure(__LINE__);
        }
        catch (const std::bad_alloc&) {
            auto reopened = Library::OpenLocal(context, directory, LibraryAccess::ReadWrite);
            if (writer.GetStatus().state != MC_LIBRARY_CONNECTED || !reopened.SameLibrary(writer)) {
                return failure(__LINE__);
            }
        }

        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK) {
            return failure(__LINE__);
        }
        auto playback = context.GetPlayback();
        const auto observed = [&](double volume, mc_playback_transport_state state) {
            const auto sample = playback.State();
            return sample && sample->volume == volume && sample->transport_state == state;
        };
        /* switch servers while the first is still preparing its initial snapshot. */
        if (!firstServer.WaitForHeldReply() || playback.Status().availability != MC_PLAYBACK_CONNECTING ||
            playback.Control(MC_PLAYBACK_NEXT) != MC_ERROR_BUSY ||
            context.ConfigurePlaybackDestination(secondLibrary) != MC_OK ||
            !wait([&] { return observed(0.75, MC_PLAYBACK_PAUSED); }) || !firstServer.ReleaseHeld(false) ||
            playback.Control(MC_PLAYBACK_NEXT) != MC_OK || !wait([&] { return observed(0.75, MC_PLAYBACK_PLAYING); }) ||
            firstCommands != 0 || secondCommands != 1)
        {
            return failure(__LINE__);
        }
        if (context.ConfigurePlaybackDestination(firstLibrary) != MC_OK ||
            !wait([&] { return observed(0.25, MC_PLAYBACK_PAUSED); }))
        {
            return failure(__LINE__);
        }
        context.SetLibrary(secondLibrary);
        if (playback.Control(MC_PLAYBACK_NEXT) != MC_OK || !wait([&] { return observed(0.25, MC_PLAYBACK_PLAYING); }) ||
            firstCommands != 1 || secondCommands != 1)
        {
            return failure(__LINE__);
        }
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !wait([&] { return observed(0.75, MC_PLAYBACK_PLAYING); }))
        {
            return failure(__LINE__);
        }
        if (first.Disconnect() != MC_OK || !connect(first) || !context.GetLibrary() ||
            context.GetLibraryStatus().state != MC_LIBRARY_CONNECTED || playback.Control(MC_PLAYBACK_NEXT) != MC_OK ||
            !wait([&] {
                const auto playbackState = playback.State();
                return playbackState && playbackState->volume == 0.75 && playbackState->position >= 2 && secondCommands == 2;
            }) || firstCommands != 1)
        {
            return failure(__LINE__);
        }

        const int64_t id = 1;
        const std::vector<int64_t> oversized(100001, id);
        if (playback.ReplaceQueue(secondLibrary.MakeTrackList(oversized.data(), oversized.size())) != MC_ERROR_REQUEST_TOO_LARGE) {
            return failure(__LINE__);
        }
        const auto tracks = secondLibrary.MakeTrackList(&id, 1);
        if (playback.HotSwapQueue(tracks, tracks.Size()) != MC_ERROR_NOT_FOUND) {
            return failure(__LINE__);
        }

        /* a retained track still selects its original library after reconnect. */
        context.SetLibrary(firstTrackLibrary);
        if (!context.GetLibrary()->SameLibrary(firstLibrary) || !observed(0.75, MC_PLAYBACK_PLAYING)) {
            return failure(__LINE__);
        }
        context.SetLibrary(secondLibrary);
        auto local = Library::OpenLocal(context, ".", LibraryAccess::ReadOnly);
        if (context.ConfigurePlaybackDestination(local) != MC_ERROR_INVALID_ARGUMENT ||
            mc_context_configure_playback_destination(context.Get(), MC_PLAYBACK_DESTINATION_LOCAL, secondLibrary.Get()) != MC_ERROR_INVALID_ARGUMENT ||
            !observed(0.75, MC_PLAYBACK_PLAYING))
        {
            return failure(__LINE__);
        }
        if (context.ConfigurePlaybackDestination(firstTrackLibrary) != MC_OK ||
            !wait([&] { return observed(0.25, MC_PLAYBACK_PLAYING); }))
        {
            return failure(__LINE__);
        }
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !wait([&] { return observed(0.75, MC_PLAYBACK_PLAYING); }))
        {
            return failure(__LINE__);
        }

        /* the controller follows the session, but old track IDs must never reach a new database. */
        secondServer.UseTestUuid(true);
        if (second.Disconnect() != MC_OK || !connect(second) ||
            !wait([&] { return observed(0.75, MC_PLAYBACK_PLAYING); }) ||
            playback.ReplaceQueue(tracks) != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }
        return true;
    }

    bool checkPlaybackModeTransport() {
        using namespace musik::core;
        using namespace musik::core::api;
        using Json = nlohmann::json;
        constexpr size_t queueLength = 10001;
        const TrackRange heldRange {
            .offset = 999,
            .limit = 1,
            .fields = { MC_TRACK_FIELD_TITLE },
        };
        std::atomic<unsigned> commands = 0;
        bool firstOverview = true;
        std::atomic<bool> awaitingRecovery = false;
        std::atomic<unsigned> displayReads = 0;
        std::atomic<unsigned> playTracks = 0;
        std::atomic<unsigned> foreignIdPages = 0;
        unsigned shutdownCalls = 0;
        bool cancelledOnShutdown = false;

        /* the server releases the final queue page and the effect of Next only
        when the test asks. no sleep or device playback is involved. */
        const auto overview = [&](unsigned revision, bool playing) {
            return Json {
                { "playback_state", playing ? "playing" : "paused" },
                { "repeat_mode", "none" }, { "playing_current_time", 3 }, { "playing_duration", 12 },
                { "volume", 0.6 }, { "stream_state", 0 }, { "has_replay_gain", false },
                { "shuffled", false }, { "muted", false }, { "queue_version", revision },
                { "track_count", revision == 1 ? queueLength : 0 }, { "play_queue_position", -1 },
                { "current_queue_index", -1 }, { "queue_uses_server_library", commands.load() < 2 }
            };
        };
        Server server(Server::PlaybackScript([&](const Json& request, Json reply,
            const Server::Reply& send, const Server::Reply& hold)
        {
            if (request.at("name") == "get_playback_overview") {
                if (std::exchange(firstOverview, false)) {
                    reply["options"] = overview(1, false);
                    hold(reply);
                    return;
                }
                if (awaitingRecovery.exchange(false)) {
                    reply["options"] = overview(1, false);
                    reply["options"]["playing_current_time"] = 8;
                    hold(reply);
                    return;
                }
                auto broadcast = reply;
                broadcast["type"] = "broadcast";
                broadcast["name"] = "playback_overview_changed";
                broadcast["options"] = overview(1, false);
                send(broadcast);
                reply["options"] = overview(1, true);
                send(reply);
            }
            else if (request.at("name") == "query_play_queue_track_ids") {
                if (commands >= 2) {
                    ++foreignIdPages;
                }
                const auto offset = request.at("options").at("offset").get<size_t>();
                const auto limit = request.at("options").at("limit").get<size_t>();
                auto ids = Json::array();
                for (size_t i = 0; i < limit && offset + i < queueLength; ++i) {
                    ids.push_back(1 + offset + i);
                }
                reply["options"] = { { "data", ids }, { "offset", offset }, { "queue_version", 1 } };
                if (offset + limit == queueLength) {
                    hold(reply);
                }
                else {
                    send(reply);
                }
            }
            else if (request.at("name") == "seek_to") {
                awaitingRecovery = true;
                reply["type"] = "broadcast";
                reply["name"] = "playback_overview_changed";
                reply["options"] = overview(1, false);
                reply["options"]["volume"] = 2;
                send(reply);
            }
            else if (request.at("name") == "play_tracks") {
                ++playTracks;
            }
            else if (request.at("name") == "query_play_queue_tracks") {
                ++displayReads;
                /* unrelated server traffic must leave the pending playback read usable. */
                auto unrelated = reply;
                unrelated["type"] = "broadcast";
                unrelated["name"] = "library_changed";
                unrelated.erase("options");
                send(unrelated);

                const auto& options = request.at("options");
                auto rows = Json::array();
                if (options.at("offset") == 1000 && options.at("limit") == 1 &&
                    options.at("fields") == Json::array({ "title", "thumbnail_id" }))
                {
                    rows.push_back({
                        { "id", 0 }, { "values", Json::array({ Json::array({ "Distant song" }), Json::array() }) },
                    });
                }
                reply["options"] = {
                    { "data", rows }, { "fields", options.at("fields") }, { "offset", options.at("offset") },
                    { "total", queueLength }, { "queue_version", options.at("queue_version") },
                };
                if (options.at("offset") == heldRange.offset) {
                    hold(reply);
                }
                else {
                    send(reply);
                }
            }
            else if (request.at("name") == "play_at_index") {
                reply["type"] = "broadcast";
                reply["name"] = "playback_overview_changed";
                reply["options"] = overview(1, false);
                reply["options"]["play_queue_position"] = request.at("options").at("index");
                send(reply);
            }
            else if (request.at("name") == "next") {
                ++commands;
                reply["type"] = "broadcast";
                reply["name"] = "playback_overview_changed";
                reply["options"] = overview(2, true);
                hold(reply);
            }
        }));
        RemoteSession session(server.Endpoint());
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_ALL;
        Context context(options);
        auto playback = context.GetPlayback();
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };

        /* without a selected server, a remote destination cannot start a connection. */
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_ERROR_NOT_FOUND ||
            !connectSession(context, session))
        {
            return failure(__LINE__);
        }
        context.SetLibrary(session.OpenLibrary());

        /* switch back while the remote is preparing its first playback snapshot.
        the late reply must not take over the retained local playback handle. */
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !server.WaitForHeldReply() || playback.Status().availability != MC_PLAYBACK_CONNECTING ||
            playback.Control(MC_PLAYBACK_NEXT) != MC_ERROR_BUSY ||
            context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK ||
            !server.ReleaseHeld(false) || !server.WaitForReleasedReply() || context.Dispatch() != MC_OK)
        {
            return failure(__LINE__);
        }
        const auto local = playback.Status();
        if (local.destination != MC_PLAYBACK_DESTINATION_LOCAL || local.availability != MC_PLAYBACK_READY ||
            commands != 0)
        {
            return failure(__LINE__);
        }

        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !wait([&] { return playback.Status().availability == MC_PLAYBACK_READY; }) ||
            !server.WaitForHeldReply() || playback.Queue() || playback.State()->transport_state != MC_PLAYBACK_PAUSED ||
            !server.ReleaseHeld(false) || !wait([&] { return playback.Queue().has_value(); }))
        {
            return failure(__LINE__);
        }
        const auto before = playback.Queue();
        /* a malformed update while paused must trigger a fresh read even though
        the queue revision has not changed and the server sends no further events. */
        if (playback.Seek(8) != MC_OK ||
            !wait([&] { return playback.Status().result == MC_ERROR_IO; }) ||
            playback.State() || !wait([&] { return !awaitingRecovery.load(); }) || !server.ReleaseHeld(false) ||
            !wait([&] { return playback.Status().availability == MC_PLAYBACK_READY; }))
        {
            std::fputs("paused playback failed to recover from an invalid overview\n", stderr);
            return failure(__LINE__);
        }
        const auto recovered = playback.State();
        const auto recoveredQueue = playback.Queue();
        if (!recovered || recovered->transport_state != MC_PLAYBACK_PAUSED || recovered->position != 8 ||
            !recoveredQueue || !before->SameEntries(*recoveredQueue))
        {
            return failure(__LINE__);
        }
        size_t count = 0;
        const auto* ids = before->Ids(count);
        if (!ids || playback.PlayQueueEntry(*before, queueLength - 1) != MC_OK ||
            !wait([&] { return playback.Queue()->CurrentIndex() == queueLength - 1; }))
        {
            return failure(__LINE__);
        }
        const auto moved = playback.Queue();
        const auto sampledAgain = playback.Queue();
        if (before->CurrentIndex() != SIZE_MAX || !before->SameEntries(*moved) ||
            moved->Ids(count) != ids || sampledAgain->Ids(count) != ids)
        {
            std::fputs("remote queue snapshots copied rows within one revision\n", stderr);
            return failure(__LINE__);
        }
        if (count != queueLength || !ids || ids[0] != 1 || ids[count - 1] != queueLength ||
            playback.Control(MC_PLAYBACK_NEXT) != MC_OK || !server.WaitForHeldReply() ||
            commands != 1 || playback.State()->transport_state != MC_PLAYBACK_PAUSED || !server.ReleaseHeld(false) ||
            !wait([&] { return playback.State()->transport_state == MC_PLAYBACK_PLAYING; }) ||
            playback.Queue()->Size() != 0 || playback.Remove(*before, 0) != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }
        /* drop the next command after the server received it. the new session
        must rebuild from the server and must never retry that command. */
        if (playback.Control(MC_PLAYBACK_NEXT) != MC_OK || !server.WaitForHeldReply() ||
            !server.ReleaseHeld(true) || !wait([&] { return playback.Status().availability != MC_PLAYBACK_READY; }) ||
            !connectSession(context, session) ||
            !wait([&] { return playback.Status().availability == MC_PLAYBACK_READY; }) ||
            !wait([&] { return playback.Queue().has_value(); }) || foreignIdPages != 0 ||
            playback.Remove(*before, 0) != MC_ERROR_STALE_SNAPSHOT || commands != 2)
        {
            return failure(__LINE__);
        }
        const auto foreignQueue = playback.Queue();
        size_t availableIds = 1;
        if (foreignQueue->Ids(availableIds) || availableIds || foreignQueue->Size() != queueLength) {
            return failure(__LINE__);
        }
        const auto foreign = foreignQueue->Tracks();
        mc_track_ref* reference = nullptr;
        if (foreign.Size() != queueLength || foreign.Id(0) != 0 || playback.Play(foreign, 0) != MC_ERROR_NOT_FOUND ||
            playback.InsertResult(foreign, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND ||
            playback.ReplaceQueue(foreign) != MC_ERROR_NOT_FOUND || displayReads != 0 ||
            mc_track_list_get_ref(foreign.Get(), 0, &reference) != MC_ERROR_NOT_FOUND ||
            reference)
        {
            return failure(__LINE__);
        }
        std::optional<mc_result> read;
        TrackPage page;
        foreign.Read(context, { 1000, 1, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_THUMBNAIL_ID } },
            [&](mc_result result, TrackPage found, std::string_view) {
                read = result;
                page = std::move(found);
            });
        if (!wait([&] { return read.has_value(); }) || *read != MC_OK || displayReads != 1 ||
            playTracks != 0 || page.Size() != 1 || !page.Track(0) || page.Id(0) != 0 || page.Track(0).Title() != "Distant song" ||
            !page.Track(0).Value(MC_TRACK_FIELD_THUMBNAIL_ID).empty())
        {
            return failure(__LINE__);
        }
        read.reset();
        const auto cancelled = foreign.Read(context, heldRange, [&](mc_result result, TrackPage, std::string_view) {
            read = result;
        });
        if (!server.WaitForHeldReply() || context.Cancel(cancelled) != MC_OK ||
            !wait([&] { return read.has_value(); }) || *read != MC_ERROR_CANCELLED || !server.ReleaseHeld(false))
        {
            return failure(__LINE__);
        }
        read.reset();
        foreign.Read(context, heldRange, [&](mc_result result, TrackPage, std::string_view) {
            read = result;
        });
        if (!server.WaitForHeldReply() || context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK ||
            !server.ReleaseHeld(false) || !wait([&] { return read.has_value(); }) || *read != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }

        /* shutdown must settle the pending metadata read once, without waiting
        for a server reply or publishing a partial page. */
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !wait([&] { return playback.Queue().has_value(); }))
        {
            return failure(__LINE__);
        }
        playback.Queue()->Tracks().Read(context, heldRange, [&](mc_result result, TrackPage found, std::string_view) {
            ++shutdownCalls;
            cancelledOnShutdown = result == MC_ERROR_CANCELLED && !found;
        });
        if (!server.WaitForHeldReply() || shutdownCalls || context.Shutdown() != MC_OK || shutdownCalls != 1 ||
            !cancelledOnShutdown || !server.ReleaseHeld(false) || !server.WaitForReleasedReply() ||
            context.Close() != MC_OK || shutdownCalls != 1)
        {
            return failure(__LINE__);
        }
        return true;
    }

    bool checkManagedRemote(const std::string& fixture) {
        using namespace musik::core;
        using namespace musik::core::api;

        Server server(true);
        RemoteSession primary(server.Endpoint());

        TrackList tracks;
        TrackPage page;
        std::optional<mc_result> completed;
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_ALL;
        Context context(options);
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        const auto remoteReady = [&] {
            const auto status = context.GetLibraryStatus();
            return status.kind == MC_LIBRARY_REMOTE && status.state == MC_LIBRARY_CONNECTED;
        };

        const auto local = context.GetDefaultLocalLibrary();
        if (context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL || !connectSession(context, primary)) {
            return failure(__LINE__);
        }
        const auto remote = primary.OpenLibrary();
        context.SetLibrary(remote);
        if (!remoteReady()) {
            return failure(__LINE__);
        }
        context.OpenTrackSearch({}, [&](mc_result result, TrackList selection, std::string_view) {
            completed = result;
            tracks = std::move(selection);
        });
        if (!wait([&] { return completed.has_value(); }) || completed != MC_OK || tracks.Size() != 2) {
            return failure(__LINE__);
        }

        /* Fill the context with reads the server will not answer. Switching
        libraries must free all 64 slots while the remote socket stays open. */
        int cancelled = 0;
        bool unexpected = false;
        for (int i = 0; i < 64; ++i) {
            context.OpenTrackSearch(TrackSearch { { kCapacitySearch } }, [&](mc_result result, TrackList, std::string_view) {
                ++cancelled;
                unexpected |= result != MC_ERROR_CANCELLED;
            });
        }
        if (!server.WaitForHeldReply(64)) {
            return failure(__LINE__);
        }
        context.SetLibrary(local);
        if (!wait([&] { return cancelled == 64; }) || unexpected || primary.State() != MC_REMOTE_CONNECTED) {
            return failure(__LINE__);
        }
        completed.reset();
        context.OpenTrackSearch({}, [&](mc_result result, TrackList, std::string_view) { completed = result; });
        if (!wait([&] { return completed.has_value(); }) || completed != MC_OK ||
            !server.ReleaseHeld(false) || !server.WaitForReleasedReply())
        {
            return failure(__LINE__);
        }
        context.SetLibrary(remote);
        if (!remoteReady()) {
            return failure(__LINE__);
        }

        auto reference = tracks.Ref(0);
        auto playback = context.GetPlayback();
        if (playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            return failure(__LINE__);
        }
        const auto remoteQueue = playback.Queue();
        context.SetLibrary(local);
        if (!remoteQueue || remoteQueue->Size() != 1 || context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL ||
            !playback.Queue()->SameEntries(*remoteQueue) ||
            playback.Remove(*remoteQueue, 0) != MC_OK)
        {
            return failure(__LINE__);
        }
        const auto localQueue = playback.Queue();
        if (!localQueue || localQueue->Size() != 0)
        {
            return failure(__LINE__);
        }

        const auto readReference = [&](bool held) {
            completed.reset();
            reference.Read(context, { MC_TRACK_FIELD_TITLE },
                [&](mc_result result, TrackPage found, std::string_view) {
                    completed = result;
                    page = std::move(found);
                });
            return (!held || server.ReleaseHeld(false)) && wait([&] { return completed.has_value(); });
        };
        if (!readReference(false) || completed != MC_OK || page.Size() != 1 || page.Track(0).Title() != "Origin") {
            return failure(__LINE__);
        }

        /* reconnecting to the same database preserves references. */
        context.SetLibrary(remote);
        if (primary.Disconnect() != MC_OK || !connectSession(context, primary) || !wait(remoteReady)) {
            return failure(__LINE__);
        }
        if (!readReference(true) || completed != MC_OK || page.Size() != 1 || page.Track(0).Title() != "Origin") {
            std::fprintf(stderr, "Retained remote read completed with %d\n", completed.value_or(MC_ERROR_BUSY));
            return failure(__LINE__);
        }
        if (playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_OK || playback.ClearQueue() != MC_OK) {
            return failure(__LINE__);
        }

        /* A separately configured connection can own the managed playback queue. */
        Server explicitServer(true);
        auto remoteOptions = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        remoteOptions.host = "127.0.0.1";
        remoteOptions.websocket_port = explicitServer.Port();
        remoteOptions.max_pending_queries = 1;
        /* destroying a session retires its queued initial snapshot. */
        bool destroyedCalled = false;
        {
            RemoteSession retired(remoteOptions);
            auto retiredListener = retired.RegisterListener(context, [&](const mc_remote_session_event&) { destroyedCalled = true; });
        }
        if (context.Dispatch() != MC_OK || destroyedCalled) {
            return failure(__LINE__);
        }
        /* destroying a session on a worker must wait for a callback using its data. */
        {
            mc_remote_session* retiring = nullptr;
            struct Callback {
                std::promise<void> started;
                std::promise<void> closing;
                std::promise<void> destroyed;
                bool waited = false;
            } state;
            const auto callback = [](void* data, const mc_remote_session_event*) {
                auto& state = *static_cast<Callback*>(data);
                state.started.set_value();
                state.closing.get_future().wait();
                state.waited = state.destroyed.get_future().wait_for(std::chrono::milliseconds(30)) ==
                    std::future_status::timeout;
            };
            mc_subscription* registration = nullptr;
            if (mc_remote_session_create(&remoteOptions, &retiring) != MC_OK ||
                mc_remote_session_register_listener(context.Get(), retiring, callback, &state, &registration) != MC_OK) {
                return failure(__LINE__);
            }
            auto destroy = std::async(std::launch::async, [&] {
                state.started.get_future().wait();
                state.closing.set_value();
                mc_remote_session_destroy(&retiring);
                state.destroyed.set_value();
            });
            const auto dispatched = context.Dispatch();
            destroy.get();
            mc_unregister_listener(&registration);
            if (dispatched != MC_OK || !state.waited) {
                return failure(__LINE__);
            }
        }
        /* moving transfers stable callback storage; assignment first retires
        the destination's previously queued observer. */
        bool movedCalled = false;
        bool displacedCalled = false;
        {
            RemoteSession moving(remoteOptions);
            auto movingListener = moving.RegisterListener(context, [&](const mc_remote_session_event&) { movedCalled = true; });
            RemoteSession transferred(std::move(moving));
            RemoteSession destination(remoteOptions);
            auto destinationListener = destination.RegisterListener(context, [&](const mc_remote_session_event&) { displacedCalled = true; });
            destination = std::move(transferred);
            if (context.Dispatch() != MC_OK || !movedCalled || displacedCalled) {
                return failure(__LINE__);
            }
        }
        RemoteSession session(remoteOptions);
        /* both subscriptions may be pending together. replacing/removing the
        library observer from an earlier remote callback must retire the old
        callback, rather than invoking its potentially freed user_data. */
        for (const bool replace : { false, true }) {
            bool retiredLibraryCalled = false;
            bool replacementLibraryCalled = false;
            bool replaced = false;
            auto selection = context.RegisterLibraryListener([&](const mc_library_event&) { retiredLibraryCalled = true; });
            auto remoteListener = session.RegisterListener(context, [&](const mc_remote_session_event&) {
                selection.UnregisterListener();
                if (replace) {
                    selection = context.RegisterLibraryListener([&](const mc_library_event&) { replacementLibraryCalled = true; });
                }
                replaced = true;
            });
            const bool wasLocal = context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL;
            context.SetLibrary(wasLocal ? remote : local);
            if (context.Dispatch() != MC_OK || !replaced || retiredLibraryCalled || replacementLibraryCalled) {
                std::fprintf(stderr, "reentrant library replacement=%d retired=%d new=%d\n",
                    replaced, retiredLibraryCalled, replacementLibraryCalled);
                return failure(__LINE__);
            }
            remoteListener.UnregisterListener();
            /* the replacement starts receiving only fresh notifications. */
            if (replace) {
                context.SetLibrary(wasLocal ? local : remote);
                if (context.Dispatch() != MC_OK || !replacementLibraryCalled) {
                    return failure(__LINE__);
                }
            }
            selection.UnregisterListener();
        }
        /* an unselected session must wake the host and deliver on dispatch,
        independently of the context's selected-library notification. */
        std::vector<mc_remote_state> states;
        const auto owner = std::this_thread::get_id();
        bool wrongThread = false;
        auto stateListener = session.RegisterListener(context, [&](const mc_remote_session_event& notification) {
            wrongThread |= std::this_thread::get_id() != owner;
            states.push_back(notification.payload.state);
        });
        if (!states.empty() || !wait([&] { return !states.empty(); }) ||
            states.back() != MC_REMOTE_DISCONNECTED)
        {
            return failure(__LINE__);
        }
        unsigned deliveries = 0;
        const auto registered = CallFromTestWorker(context.Get(), [&] {
            stateListener = session.RegisterListener(context, [&, count = 0u](const mc_remote_session_event& notification) mutable {
                deliveries = ++count;
                wrongThread |= std::this_thread::get_id() != owner;
                states.push_back(notification.payload.state);
            });
            return MC_OK;
        });
        if (registered != MC_OK || !wait([&] { return deliveries == 1; })) {
            return failure(__LINE__);
        }
        completed.reset();
        session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { completed = result; });
        if (!wait([&] { return completed.has_value(); }) || completed != MC_OK) {
            return failure(__LINE__);
        }

        if (!wait([&] { return !states.empty() && states.back() == MC_REMOTE_CONNECTED; }) || wrongThread || deliveries < 2) {
            return failure(__LINE__);
        }
        /* replacing an observer discards queued delivery to the old callback. */
        bool retiredCalled = false;
        stateListener = session.RegisterListener(context, [&](const mc_remote_session_event&) { retiredCalled = true; });
        stateListener.UnregisterListener();
        if (context.Dispatch() != MC_OK || retiredCalled) {
            return failure(__LINE__);
        }

        bool removed = false;
        stateListener = session.RegisterListener(context, [&](const mc_remote_session_event&) {
            stateListener.UnregisterListener();
            removed = true;
        });
        if (!wait([&] { return removed; })) {
            return failure(__LINE__);
        }
        stateListener = session.RegisterListener(context, [&](const mc_remote_session_event& notification) { states.push_back(notification.payload.state); });

        auto explicitLibrary = session.OpenLibrary();
        if (mc_context_set_library(context.Get(), explicitLibrary.Get()) != MC_OK) {
            return failure(__LINE__);
        }
        completed.reset();
        context.OpenTrackSearch({}, [&](mc_result result, TrackList selection, std::string_view) {
            completed = result;
            tracks = std::move(selection);
        });
        if (!wait([&] { return completed.has_value(); }) || completed != MC_OK || tracks.Size() != 2) {
            return failure(__LINE__);
        }
        if (playback.UseTrack(tracks.Ref(0), MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            return failure(__LINE__);
        }
        completed.reset();
        context.OpenTrackSearch(TrackSearch { { kHeldSearch } }, [&](mc_result result, TrackList, std::string_view) {
            completed = result;
        });
        if (!explicitServer.WaitForHeldReply()) {
            return failure(__LINE__);
        }
        std::optional<mc_result> excessStatus;
        context.OpenTrackSearch({}, [&](mc_result result, TrackList, std::string_view) { excessStatus = result; });
        if (!wait([&] { return excessStatus.has_value(); }) || excessStatus != MC_ERROR_BUSY || completed) {
            return failure(__LINE__);
        }

        /* opening the same session again gives it a separate source filter.
        cancel reads that used the previous selection. */
        auto otherLibrary = session.OpenLibrary();
        otherLibrary.SelectSources({0});
        context.SetLibrary(otherLibrary);
        if (!explicitServer.ReleaseHeld(false) || !wait([&] { return completed.has_value(); }) ||
            completed != MC_ERROR_CANCELLED)
        {
            return failure(__LINE__);
        }

        /* two handles for one library share IDs but retain their own filters. */
        const auto id = tracks.Id(0);
        auto alias = otherLibrary.MakeTrackList(&id, 1);
        if (playback.InsertResult(alias, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            return failure(__LINE__);
        }
        const auto aliases = playback.Queue();
        size_t count = 0;
        const auto* ids = aliases ? aliases->Ids(count) : nullptr;
        if (!ids || count != 2 || ids[0] != id || ids[1] != id) {
            return failure(__LINE__);
        }
        const size_t order[] { 1, 0, 1 };
        const auto copied = aliases->Tracks().CopyRows(order, 3);
        if (copied.Size() != 3 || !copied.Ref(0).GetLibrary().GetScope().Get()->sources ||
            copied.Ref(1).GetLibrary().GetScope().Get()->sources ||
            !copied.Ref(2).GetLibrary().GetScope().Get()->sources ||
            playback.Remove(*aliases, 1) != MC_OK)
        {
            return failure(__LINE__);
        }

        completed.reset();
        explicitLibrary.OpenTrackSearch(context, {}, [&](mc_result result, TrackList list, std::string_view) {
            completed = result == MC_OK && list.Size() == 2 ? MC_OK : MC_ERROR_INTERNAL;
        });
        if (!explicitServer.ReleaseHeld(false) || !wait([&] { return completed.has_value(); }) || completed != MC_OK) {
            return failure(__LINE__);
        }
        if (session.Disconnect() != MC_OK ||
            !wait([&] { return context.GetLibraryStatus().state == MC_LIBRARY_DISCONNECTED &&
                states.back() == MC_REMOTE_DISCONNECTED; }))
        {
            return failure(__LINE__);
        }
        if (context.GetLibrary() || playback.Queue()->Size() != 1 ||
            mc_context_set_library(context.Get(), explicitLibrary.Get()) != MC_ERROR_NOT_FOUND)
        {
            return failure(__LINE__);
        }
        completed.reset();
        session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { completed = result; });
        if (!wait([&] { return completed.has_value() && context.GetLibrary().has_value(); }) || completed != MC_OK) {
            return failure(__LINE__);
        }
        const auto restored = context.GetLibrary()->GetScope();
        if (!restored.Get()->sources || restored.Get()->sources->count != 1 ||
            restored.Get()->sources->ids[0] != 0 || explicitLibrary.GetScope().Get()->sources ||
            playback.Queue()->Size() != 1 ||
            playback.UseTrack(tracks.Ref(0), MC_PLAYBACK_TRACK_APPEND) != MC_OK || playback.Queue()->Size() != 2)
        {
            return failure(__LINE__);
        }
        context.SetLibrary(local);
        if (context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL) {
            return failure(__LINE__);
        }
        /* a different database cannot inherit the old queue, even while
        the app is browsing the local library. */
        explicitServer.UseTestUuid(true);
        if (session.Disconnect() != MC_OK) {
            return failure(__LINE__);
        }
        /* let the replacement go offline before the playback host handles
        either notification. the old IDs must still disappear. */
        mc_context_options requestOptions = MC_CONTEXT_OPTIONS_DEFAULT;
        requestOptions.services = MC_SERVICE_NONE;
        Context requests(requestOptions);
        completed.reset();
        const auto login = session.Connect(requests, [&](mc_result result, mc_remote_state, std::string_view) {
            completed = result;
        });
        if (requests.Wait(login) != MC_OK || completed != MC_OK || session.Disconnect() != MC_OK ||
            context.Dispatch() != MC_OK || playback.Queue()->Size() != 0 ||
            explicitLibrary.GetStatus().state != MC_LIBRARY_DISCONNECTED ||
            playback.UseTrack(tracks.Ref(0), MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND)
        {
            return failure(__LINE__);
        }
        if (!checkLibraryHostReadCancellation(context, host, fixture)) {
            return failure(__LINE__);
        }

        /* a caller-owned session can outlive its context without retaining
        host callback state or delivering a queued initial notification. */
        bool afterShutdown = false;
        stateListener = session.RegisterListener(context, [&](const mc_remote_session_event&) { afterShutdown = true; });
        if (context.Close() != MC_OK || afterShutdown || session.Disconnect() != MC_OK)
        {
            return failure(__LINE__);
        }
        return !afterShutdown;
    }
}

/* Run parity, managed runtime, or malformed-response scenarios in an isolated runtime. */
int main(int argc, char** argv) {
    try {
#ifdef MUSIKCUBE_TEST_TUI_LIBRARIES
        if (argc == 2 && std::strcmp(argv[1], "--tui-libraries") == 0) {
            return checkTuiLibraries() ? 0 : 1;
        }
#endif
        if (argc == 2 && std::strcmp(argv[1], "--serve-tui-playback") == 0) {
            return serveTuiPlayer();
        }
        if (argc == 2 && std::strcmp(argv[1], "--serve-installed") == 0) {
            Server server(true);
            std::printf("%u\n", static_cast<unsigned>(server.Port()));
            std::fflush(stdout);

            std::string command;
            if (!std::getline(std::cin, command) || command != "release" || !server.ReleaseHeld(false)) {
                return 1;
            }
            /* Keep the socket alive for the installed client's retained-track read. */
            return std::getline(std::cin, command) ? 1 : 0;
        }
        if (argc > 1 && std::strcmp(argv[1], "--socket-worker") == 0) {
            return checkSocketWorker() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--parity") == 0) {
            return argc == 3 && checkBackendParity(argv[2]) ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--versions") == 0) {
            return checkRemoteVersions() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--reconnect") == 0) {
            return checkRemoteReconnect() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--shared-queue-file") == 0) {
            return checkSharedQueueFile() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--background-queue") == 0) {
            return checkBackgroundQueueRestore() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--playback-mode") == 0) {
            return checkPlaybackModeTransport() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--isolated-contexts") == 0) {
            return checkIsolatedContexts() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--controller-selection") == 0) {
            return checkControllerSelection() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--playback-traffic") == 0) {
            return checkPlaybackTraffic() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--managed") == 0) {
            return argc == 3 && checkManagedRemote(argv[2]) ? 0 : 1;
        }
        Server server;
        Listener listener;
        WebSocketClient client(listener, false, 2);
        client.Connect("127.0.0.1", server.Port(), "", false);
        if (!listener.WaitForConnection()) {
            return 1;
        }

        const auto enqueue = [&](std::string name) {
            auto query = std::make_shared<SearchTrackListQuery>(
                SearchTrackListQuery::MatchType::Substring, "", TrackSortType::Album);
            auto completion = [&listener, name](auto error) { listener.QueryFinished(name, error); };
            return client.EnqueueQuery(query, client.ConnectionVersion(), completion);
        };
        if (enqueue("malformed") != MC_OK || !listener.WaitForFailures(1) ||
            enqueue("unanswered") != MC_OK || !listener.WaitForFailures(2))
        {
            return 1;
        }
        client.Disconnect();
        if (!listener.Matches("malformed", "unanswered")) {
            return 1;
        }
        if (checkRemoteAbi() && checkPlaylistNotifications()) {
            return 0;
        }
        std::fputs("Remote library ABI contract failed\n", stderr);
        return 1;
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "Remote query transport failed: %s\n", error.what());
        return 1;
    }
}
