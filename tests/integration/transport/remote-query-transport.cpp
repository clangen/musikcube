#include <musikcore/api-impl/library/ConfiguredLibraries.h>
#include "TestTransport.h"

#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/TrackMetadataQuery.h>
#include <atomic>
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/DirectoryTrackListQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#include <musikcore/library/query/AllCategoriesQuery.h>
#include <musikcore/library/query/SavePlaylistQuery.h>
#include <musikcore/library/query/PersistedPlayQueueQuery.h>
#include <musikcore/library/query/DeletePlaylistQuery.h>
#include <musikcore/library/LibraryServices.h>
#include <musikcore/api-impl/sdk/library-operation-submit.h>
#include <musikcore/api-impl/sdk/request.h>
#include <musikcore/musikcore.hpp>
#include <musikcore/net/WebSocketClient.h>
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
#include <thread>
#include <algorithm>
#include <cstring>
#include <iostream>

namespace {
    /* Print the failed contract's source line while preserving the fixture's boolean assertion flow. */
    bool failure(int line) {
        std::fprintf(stderr, "Remote API contract failed at line %d\n", line);
        return false;
    }
    constexpr int64_t kPlaylistId = 7;
    constexpr int kAppendPlaylistOperation = 4;
    constexpr char kHeldSearch[] = "Held remote search";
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
                PlaybackScript playbackScript = {}, std::function<bool()> accept = {}, std::string password = {},
                unsigned albumSeconds = 10)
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
                this->socket.set_message_handler([this, library, local, version = std::move(version),
                    closeAfterAuthentication, holdFirstProjection, albumSeconds, password = std::move(password), playbackScript = std::move(playbackScript)](auto connection, auto message) {
                    const nlohmann::json request = nlohmann::json::parse(message->get_payload());
                    auto reply = nlohmann::json { { "id", request.at("id") }, { "name", request.at("name") }, { "type", "response" } };
                    if (request.at("name") == "authenticate") {
                        reply["options"]["authenticated"] = password.empty() || request.at("options").at("password") == password;
                        if (playbackScript) {
                            reply["options"]["environment"]["api_version"] = 22;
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
                        const auto command = musik::core::library::QueryRegistry::CreateLocalQueryFor(
                            raw, local);
                        if (!command || !local->EnqueueAndWait(command) ||
                            command->GetStatus() != musik::core::db::IQuery::Finished)
                        {
                            this->socket.close(connection, websocketpp::close::status::going_away, "Query failed");
                            return;
                        }
                        reply["options"]["raw_query_data"] = command->SerializeResult();
                        if (query.at("name") == SearchTrackListQuery::kQueryName &&
                            query.at("options").at("filter") == kHeldSearch)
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
                            reply["options"]["raw_query_data"] = nlohmann::json {
                                { "result", {
                                    { "headers", { 0 } }, { "durations", { { "0", albumSeconds } } },
                                    { "trackList", { 42, 17 } }
                                } }
                            }.dump();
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
                        else if (query.at("name") == musik::core::library::query::CategoryListQuery::kQueryName) {
                            reply["options"]["raw_query_data"] = nlohmann::json {
                                { "result", { { { "id", kPlaylistId }, { "value", "Loopback Playlist" }, { "type", "playlists" } } } }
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

            bool WaitForArtworkRequest() {
                std::unique_lock lock(this->heldMutex);
                if (!this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this] { return this->httpHeld; })) {
                    return false;
                }
                this->httpHeld = false;
                return true;
            }

            void HoldMetadata(int64_t id) { this->heldMetadataId = id; }

            bool WaitForHeldReply() {
                std::unique_lock<std::mutex> lock(this->heldMutex);
                return this->heldChanged.wait_for(lock, std::chrono::seconds(5), [this] {
                    return bool(this->held);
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
            bool closed = false;
            bool heldProjection = false;
            bool httpHeld = false;
            bool released = false;
            std::atomic<int64_t> heldMetadataId { 0 };
    };

    /* Owns observations shared by the test and client threads. Neither copyable nor movable. */
    class Listener final : public WebSocketClient::Listener {
        public:
            void OnClientMessage(const nlohmann::json& message) override {
                std::lock_guard lock(this->mutex);
                this->messages.push_back(message.at("name").get<std::string>());
            }

            /* Ignore authentication failures in this fixture; its deterministic server accepts authentication. */
            void OnClientInvalidPassword(Client*) override {}
            /* Publish connection readiness under the listener mutex and wake deadline-based observers. */
            void OnClientStateChanged(Client*, State state, State) override {
                std::lock_guard<std::mutex> lock(this->mutex);
                this->connected = state == State::Connected;
                this->changed.notify_all();
            }
            /* Record unexpected successes so malformed/disconnected response tests cannot pass silently. */
            void OnClientQuerySucceeded(Client*, const std::string&, Client::Query) override {
                std::lock_guard<std::mutex> lock(this->mutex);
                ++this->successes;
                this->changed.notify_all();
            }
            /* Retain failed request IDs and reasons in delivery order for exactly-once assertions. */
            void OnClientQueryFailed(Client*, const std::string& id, Client::Query, QueryError error) override {
                std::lock_guard<std::mutex> lock(this->mutex);
                this->failures.emplace_back(id, error);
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
    /* Hold real socket replies across selection/reconnect/teardown so old generations cannot edit the
       current queue or complete requests twice. */
    bool checkRemoteAbi() {
        using namespace musik::core;
        using namespace musik::core::api;

        Server server(true);
        const auto settings = musik::core::Settings::ForComponent(prefs::components::Settings);
        settings->SetString(prefs::keys::RemoteLibraryHostname, "127.0.0.1");
        settings->SetInt(prefs::keys::RemoteLibraryWssPort, server.Port());
        settings->SetInt(prefs::keys::LibraryType, static_cast<int>(LibraryService::Type::Remote));
        settings->SetBool(prefs::keys::SaveSessionOnExit, false);
        struct SelectionNotice {
            Context* context = nullptr;
            bool local = false;
        } notice;
        std::vector<mc_indexer_event> indexEvents;
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_ALL;
        Context context(options);
        notice.context = &context;
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };

        if (!wait([&] { return context.GetLibrary().has_value(); }) ||
            context.GetLibraryStatus().kind != MC_LIBRARY_REMOTE ||
            context.GetLibraryStatus().state != MC_LIBRARY_CONNECTED ||
            context.GetLibraryStatus().endpoint.empty())
        {
            return failure(__LINE__);
        }

        /* The local indexer remains addressable with a remote library selected. */
        api::Indexer indexer(context);
        const auto originalPaths = indexer.Paths();
        const auto testPath = GetDataDirectory() + "/indexer-contract-path";
        if (indexer.AddPath(testPath) != MC_OK) {
            return failure(__LINE__);
        }
        const auto addedPaths = indexer.Paths();
        if (std::find(addedPaths.begin(), addedPaths.end(), testPath) == addedPaths.end() ||
            indexer.RemovePath(testPath) != MC_OK || indexer.Paths() != originalPaths ||
            indexer.SetCallback([](void* data, mc_indexer_event event, int) {
                static_cast<std::vector<mc_indexer_event>*>(data)->push_back(event);
            }, &indexEvents) != MC_OK ||
            indexer.Schedule(MC_INDEXER_SCAN_LOCAL) != MC_OK ||
            !wait([&] {
                const auto started = std::find(indexEvents.begin(), indexEvents.end(), MC_INDEXER_STARTED);
                return started != indexEvents.end() &&
                    std::find(started, indexEvents.end(), MC_INDEXER_FINISHED) != indexEvents.end();
            }))
        {
            return failure(__LINE__);
        }

        /* An initial upgrade scan may have produced the events above. Once it
        finishes, schedule another scan and require its own start and finish. */
        indexEvents.clear();
        if (indexer.Schedule(MC_INDEXER_SCAN_LOCAL) != MC_OK ||
            !wait([&] {
                const auto started = std::find(indexEvents.begin(), indexEvents.end(), MC_INDEXER_STARTED);
                return started != indexEvents.end() &&
                    std::find(started, indexEvents.end(), MC_INDEXER_FINISHED) != indexEvents.end();
            }) || indexer.SetCallback(nullptr) != MC_OK)
        {
            return failure(__LINE__);
        }

        if (context.SetLibraryChangedCallback([](void* data, bool selectionChanged) {
            auto& notice = *static_cast<SelectionNotice*>(data);
            if (selectionChanged && notice.context->GetLibraryStatus().kind == MC_LIBRARY_LOCAL) {
                notice.local = notice.context->GetLibrary().has_value();
            }
        }, &notice) != MC_OK || mc_context_set_library(context.Get(), nullptr) != MC_ERROR_UNSUPPORTED)
        {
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

        OpenTrackSearch(
            context, TrackSearch { { "Origin" } }, [&](mc_result result, TrackList found, std::string_view) {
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
        ReadTracks(context, tracks, range, receive);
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

        /* Switch before releasing a cancelled remote read. The next remote request stays on its origin. */
        const auto pending = ReadTracks(context, tracks, range, receive);
        if (context.SelectLibrary(MC_LIBRARY_LOCAL) != MC_OK || notice.local ||
            context.Dispatch() != MC_OK || !notice.local)
        {
            return failure(__LINE__);
        }
        if (playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND) {
            return failure(__LINE__);
        }
        if (playback.HotSwapQueue(tracks, 0) != MC_ERROR_NOT_FOUND) {
            return failure(__LINE__);
        }
        if (playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND) {
            return failure(__LINE__);
        }
        if (queueSize() != 0) {
            return failure(__LINE__);
        }
        if (context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL || !context.GetLibrary()) {
            return failure(__LINE__);
        }
        QueryTracks(context, TrackQuery { { "" } }, receive);
        if (!dispatch(3) || status != MC_OK) {
            std::fprintf(stderr, "Local handoff: status=%d calls=%u\n", status, calls);
            return failure(__LINE__);
        }

        if (context.Cancel(pending) != MC_OK || !dispatch(4) || status != MC_ERROR_CANCELLED ||
            !server.ReleaseHeld(false))
        {
            return failure(__LINE__);
        }
        ReadTrack(context, reference, { MC_TRACK_FIELD_TITLE }, receive);
        if (!server.ReleaseHeld(true) || !dispatch(5) || status != MC_ERROR_IO) {
            return failure(__LINE__);
        }

        /* Reconnecting creates a new connectionVersion even when the endpoint stays the same. */
        const auto remote = std::dynamic_pointer_cast<library::RemoteLibraryService>(musik::core::library::DefaultRemoteService());
        remote->Connect();
        if (context.SelectLibrary(MC_LIBRARY_REMOTE) != MC_OK) {
            return failure(__LINE__);
        }
        std::optional<Library> reconnected;
        if (!wait([&] { return bool(reconnected = context.GetLibrary()); }) ||
            playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND)
        {
            return failure(__LINE__);
        }
        ReadTrack(context, reference, { MC_TRACK_FIELD_TITLE }, receive);
        if (!dispatch(6) || status != MC_ERROR_IO) {
            return failure(__LINE__);
        }

        OpenPlaylist(context, *reconnected, 1,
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

        /* The new connectionVersion returns the same ID. Only its new reference can edit the queue. */
        const auto current = tracks.Ref(0);
        if (current.Id() != reference.Id() ||
            playback.UseTrack(current, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
            playback.UseTrack(reference, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND ||
            queueSize() != 1 || queueId(0) != current.Id())
        {
            return failure(__LINE__);
        }

        bool listed = false;
        ListPlaylists(context, *reconnected, [&](mc_result result, auto playlists, std::string_view) {
            listed = result == MC_OK && playlists.size() == 1 &&
                playlists.front().id == kPlaylistId && playlists.front().name == "Loopback Playlist";
            ++calls;
        });
        if (!server.ReleaseHeld(false) || !dispatch(8) || !listed) {
            return failure(__LINE__);
        }
        const auto written = [&](mc_result result, int64_t id, std::string_view) {
            status = id == kPlaylistId ? result : MC_ERROR_NOT_FOUND;
            ++calls;
        };
        AppendPlaylistByIds(context, *reconnected, kPlaylistId, { 42, 17, 42 }, written);
        if (!server.ReleaseHeld(false) || !dispatch(9) || status != MC_OK) {
            return failure(__LINE__);
        }
        DeletePlaylist(context, *reconnected, kPlaylistId, written);
        if (!server.ReleaseHeld(false) || !dispatch(10) || status != MC_OK) {
            return failure(__LINE__);
        }

        const auto receiveSelection = [&](mc_result result, TrackList selection, std::string_view) {
            status = result;
            tracks = std::move(selection);
            ++calls;
        };
        OpenCategory(context, *reconnected, MC_TRACK_FIELD_ALBUM, 1, MC_TRACK_SEARCH_ALBUM, receiveSelection);
        if (!server.ReleaseHeld(false) || !dispatch(11) || status != MC_OK || tracks.Size() != 3 ||
            !tracks.StartsAlbum(2) || tracks.AlbumDurationSeconds(2) != 4)
        {
            return failure(__LINE__);
        }
        const auto album = std::move(tracks);
        OpenDirectory(context, *reconnected, "/remote/music", receiveSelection);
        if (!server.ReleaseHeld(false) || !dispatch(12) || status != MC_OK || tracks.Size() != 3 ||
            tracks.Id(0) != 42 || tracks.Id(1) != 17 || tracks.Id(2) != 42 || !tracks.StartsAlbum(0))
        {
            return failure(__LINE__);
        }

        OpenTrackSearch(context, *reconnected, TrackSearch { { "Invalid IDs" } }, receiveSelection);
        if (!server.ReleaseHeld(false) || !dispatch(13) || status != MC_ERROR_IO || tracks) {
            return failure(__LINE__);
        }

        /* Album menu replies and previously loaded albums cannot edit the queue after reconnect. */
        OpenCategory(context, *reconnected, MC_TRACK_FIELD_ALBUM, 1, MC_TRACK_SEARCH_ALBUM, receiveSelection);
        if (!server.WaitForHeldReply()) {
            return failure(__LINE__);
        }
        const auto connectionVersion = remote->WebSocketClient().ConnectionVersion();
        remote->Disconnect();
        if (!wait([&] { return !context.GetLibrary(); }) ||
            context.GetLibraryStatus().state == MC_LIBRARY_CONNECTED)
        {
            return failure(__LINE__);
        }
        remote->Connect();
        if (!wait([&] {
            const auto connected = remote->WebSocketClient().ConnectionVersion();
            return connected != musik::core::StateVersion{} && connected != connectionVersion && (reconnected = context.GetLibrary());
        }) || !server.ReleaseHeld(false) || !dispatch(14) || status != MC_ERROR_IO || tracks)
        {
            return failure(__LINE__);
        }
        const auto preservedSize = queueSize();
        if (playback.Play(album, 0) != MC_ERROR_NOT_FOUND ||
            playback.InsertResult(album, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND ||
            queueSize() != preservedSize)
        {
            return failure(__LINE__);
        }

        std::vector<std::string> fields;
        ListCategoryFields(context, [&](mc_result result, std::vector<std::string> values, std::string_view) {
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
            const auto request = OpenTrackSearch(context, *reconnected, TrackSearch { { "Origin" } },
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

    bool checkScopeAcceptance(musik::core::api::Context& context, musik::core::runtime::MessageQueue& host,
        const musik::core::api::Library& local, const musik::core::api::Library& remote, const char* database)
    {
        using namespace musik::core;
        using namespace musik::core::api;
        constexpr int64_t fileId = 900001, providerId = 900002, hiddenId = 900003;
        const auto events = std::make_shared<PlaylistEvents>();
        host.RegisterForBroadcasts(events);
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
                const bool completed = AwaitTestHost(host, [&] {
                    return context.Dispatch() == MC_OK && predicate();
                });
                if (!completed) {
                    /* accepted callbacks borrow this function's stack. stop
                    before unwinding can leave those callbacks dangling. */
                    std::fputs("scope acceptance request exceeded its completion deadline\n", stderr);
                    std::abort();
                }
                return completed;
            };
            mc_result status = MC_ERROR_INTERNAL;
            bool done = false;
            TrackList retained;
            OpenTrackSearch(
                context, selected, { "Scope acceptance" }, [&](mc_result result, TrackList tracks, std::string_view) {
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
                OpenTrackSearch(context, selected, { "Scope acceptance" },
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
                for (const mc_string_view field :
                    { mc_string_view { "genre", 5 }, mc_string_view { "artist", 6 }, mc_string_view { "album", 5 } })
                {
                    categories = {};
                    auto query = mc_related_categories_query MC_RELATED_CATEGORIES_QUERY_DEFAULT;
                    query.field = field;
                    query.filter.track_filter = { "Scope acceptance", 16 };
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
                            context.Get(), selected.Get(), { nullptr, 0 },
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
            ReadTracks(context, retained, { 1, 1, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_SOURCE_ID } },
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
            ReadTrack(context, retainedRef, { MC_TRACK_FIELD_TITLE },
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
            SetTrackRating(context, retainedRef, 3, [&](mc_result result, std::string_view) {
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
            auto direct = MakeTrackList(selected, directIds, 4);
            done = false;
            ReadTracks(context, direct, { 0, 4, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_RATING } },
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
                OpenPlaylist(context, selected, id, [&](mc_result result, TrackList rows, std::string_view) {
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
            auto create = mc_playlist_create_options MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
            create.name = { "Scope acceptance playlist", 25 };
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
                OpenPlaylist(context, selected, globalId, [&](mc_result result, TrackList rows, std::string_view) {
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
            if (mc_library_save_playlist_async(context.Get(), selected.Get(), globalId, { "", 0 },
                    mixed, 3, receiveWrite, &write, &request) != MC_OK ||
                !writeMatches(MC_OK) || !contents(globalId, { fileId, providerId, fileId })) {
                return failure(__LINE__);
            }
            done = false;
            TrackList pendingContents;
            OpenPlaylist(context, selected, globalId, [&](mc_result result, TrackList rows, std::string_view) {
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
            ListPlaylists(context, selected, [&](mc_result result, std::vector<PlaylistEntry>, std::string_view) {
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
                            : mc_library_save_playlist_async(context.Get(), selected.Get(), ownedId, { nullptr, 0 },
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
                if (mc_library_save_playlist_async(context.Get(), selected.Get(), ownedId, { nullptr, 0 }, duplicates,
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
    bool checkBackendParity(const char* database, bool searchOnly = false) {
        using namespace musik::core;
        using namespace musik::core::api;
        // Exercise restoration across the first connection to the fixture server.
        CoreRuntime runtime(/*connectRemote=*/false);
        auto& host = runtime.Queue();
        const auto settings = musik::core::Settings::ForComponent(prefs::components::Settings);
        settings->SetInt(prefs::keys::LibraryType, static_cast<int>(LibraryService::Type::Local));
        const auto local = OpenFixtureLibrary();
        if (!local) {
            return failure(__LINE__);
        }
        Server server(false, musik::core::library::DefaultLocalService());
        mc_remote_state connectionState = MC_REMOTE_DISCONNECTED;
        Context context(TestHostOptions(host));
        /* a standalone library in a running engine must never submit work to the active backend. */
        {
            const Library library(musik::core::sdk::fs::pathToUtf8(
                musik::core::sdk::fs::pathFromUtf8(database).parent_path()));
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
            const auto writeStatus = mc_library_save_playlist_async(context.Get(), library.Get(), 1, {}, &trackId, 1,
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
        mc_remote_options options = MC_REMOTE_OPTIONS_DEFAULT;
        constexpr std::string_view loopback = "127.0.0.1";
        options.host = { loopback.data(), loopback.size() };
        options.websocket_port = server.Port();
        RemoteSession session(options);

        const auto connect = [&] {
            connectionState = MC_REMOTE_CONNECTING;
            const auto request = session.Connect(context,
                [&](mc_result result, mc_remote_state state, std::string_view) {
                    connectionState = result == MC_OK ? state : MC_REMOTE_DISCONNECTED;
                });
            const bool completed = request && AwaitTestHost(host, [&] {
                return context.Dispatch() == MC_OK && connectionState != MC_REMOTE_CONNECTING;
            });
            return completed && connectionState == MC_REMOTE_CONNECTED && session.State() == MC_REMOTE_CONNECTED;
        };
        if (!connect()) {
            return failure(__LINE__);
        }
        const auto remote = std::make_shared<const Library>(session.OpenLibrary());
        if (musik::core::library::DefaultRemoteService()->Indexer() != nullptr) {
            return failure(__LINE__);
        }

        if (searchOnly) {
            int64_t first = 0;
            for (const auto& target : { local, remote }) {
                TrackList named, typed;
                mc_result status = MC_ERROR_INTERNAL;
                size_t calls = 0;
                const auto wait = [&](size_t count) {
                    return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && calls == count; }) &&
                        status == MC_OK;
                };
                OpenTrackSearch(context, *target, {}, [&](mc_result outcome, TrackList value, std::string_view) {
                    named = std::move(value);
                    status = outcome;
                    ++calls;
                });
                if (!wait(1) || !named.Size() || (first && named.Id(0) != first)) {
                    return failure(__LINE__);
                }
                first = named.Id(0);

                auto options = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
                options.limit = 1;
                mc_request_id request = 0;
                const auto owner = std::this_thread::get_id();
                bool dispatchedOnOwner = false;
                if (library::SubmitOperation(target->Get()->instance, context.Get(),
                        library::BackendRequest(MC_LIBRARY_OPERATION_TRACK_SEARCH, options),
                        [&](mc_result outcome, library::LibraryBackendResult value, const mc_error*) {
                            auto* tracks = std::get_if<std::unique_ptr<mc_track_list>>(&value);
                            typed = TrackList(tracks ? tracks->release() : nullptr);
                            dispatchedOnOwner = std::this_thread::get_id() == owner;
                            status = outcome;
                            ++calls;
                        }, &request) != MC_OK ||
                    !request || !wait(2) || !dispatchedOnOwner || typed.Size() != 1 || typed.Id(0) != first)
                {
                    return failure(__LINE__);
                }

                OpenTrackSearch(context, *target, {}, [&](mc_result outcome, TrackList value, std::string_view) {
                    named = std::move(value);
                    status = outcome;
                    ++calls;
                });
                library::LibraryBackendResult workerResult;
                mc_result workerStatus = MC_ERROR_INTERNAL;
                std::thread worker([&] {
                    workerStatus = library::ExecuteLibraryOperation(target->Get()->instance,
                        library::BackendRequest(MC_LIBRARY_OPERATION_TRACK_SEARCH, options), workerResult);
                });
                worker.join();
                const auto workerTracks = std::get_if<std::unique_ptr<mc_track_list>>(&workerResult);
                if (workerStatus != MC_OK || !workerTracks || mc_track_list_get_count(workerTracks->get()) != 1 ||
                    mc_track_list_get_id(workerTracks->get(), 0) != first || calls != 2)
                {
                    return failure(__LINE__);
                }
                if (!wait(3) || named.Id(0) != first) {
                    return failure(__LINE__);
                }
            }
            auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
            options.services = MC_SERVICE_NONE;
            mc_context* secondContext = nullptr;
            const auto secondAdmission = mc_context_create(&options, &secondContext, nullptr);
            if (secondAdmission != MC_ERROR_BUSY || secondContext) {
                mc_context_destroy(&secondContext);
                return failure(__LINE__);
            }
            return true;
        }

        std::vector<std::pair<int64_t, uint64_t>> localSearchRows;
        for (const auto& library : { local, remote }) {
            context.SetLibrary(*library);
            auto matches = std::make_shared<std::optional<bool>>();
            CategoryNameQuery initialCategory;
            initialCategory.field = MC_TRACK_FIELD_ARTIST;
            initialCategory.nameFilter = "Fixture";
            FilterCategoriesByName(
                context, initialCategory, [matches](mc_result status, CategoryPage page, std::string_view) {
                    const auto& categories = page.entries;
                    *matches = status == MC_OK && categories.size() == 1 &&
                        categories.front().value == "Fixture Artist";
                });
            if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && matches->has_value(); }) ||
                !matches->value())
            {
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
                return AwaitTestHost(host,
                           [&] {
                               return context.Dispatch() == MC_OK && categories.done;
                           }) &&
                    categories.status == MC_OK;
            };
            auto categoryQuery = mc_related_categories_query MC_RELATED_CATEGORIES_QUERY_DEFAULT;
            categoryQuery.field = { "genre", 5 };
            categoryQuery.filter.track_filter = { "Evening", 7 };
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows[0].second != "Electronic")
            {
                return failure(__LINE__);
            }
            const mc_category_selection selection { { "genre", 5 }, categories.rows[0].first };
            categories = {};
            categoryQuery.filter.track_filter = { "Morning", 7 };
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows[0].second != "Ambient") {
                return failure(__LINE__);
            }
            LibraryFilter multiFilter;
            multiFilter.selections = { { "genre", selection.key }, { "genre", categories.rows[0].first },
                { "genre", selection.key } };
            for (int64_t key = 100000; key < 101000; ++key) {
                multiFilter.selections.push_back({ "genre", key });
            }
            TrackQuery multiQuery;
            multiQuery.filter = multiFilter;
            multiQuery.limit = 10;
            std::optional<mc_result> multiStatus;
            TrackPage multiPage;
            QueryTracks(context, *library, multiQuery, [&](mc_result result, TrackPage page, std::string_view) {
                multiStatus = result;
                multiPage = std::move(page);
            });
            if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && multiStatus.has_value(); }) ||
                multiStatus != MC_OK || multiPage.Total() != 2 || multiPage.Size() != 2) {
                std::fprintf(stderr, "multi page kind=%d status=%d total=%zu rows=%zu\n",
                    library == local ? 0 : 1, multiStatus.value_or(-1), multiPage.Total(), multiPage.Size());
                return failure(__LINE__);
            }
            multiStatus.reset();
            TrackList multiTracks;
            OpenTrackSearch(context, *library, TrackSearch { multiFilter },
                [&](mc_result result, TrackList tracks, std::string_view) {
                    multiStatus = result;
                    multiTracks = std::move(tracks);
                });
            if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && multiStatus.has_value(); }) ||
                multiStatus != MC_OK || multiTracks.Size() != 2) {
                return failure(__LINE__);
            }
            std::vector<std::pair<int64_t, uint64_t>> searchRows;
            for (size_t i = 0; i < multiTracks.Size(); ++i) {
                searchRows.emplace_back(multiTracks.Id(i), multiTracks.AlbumDurationSeconds(i));
            }
            if (library == local) {
                localSearchRows = std::move(searchRows);
            }
            else if (searchRows != localSearchRows) {
                return failure(__LINE__);
            }
            std::vector<mc_category_selection> alternatives;
            alternatives.reserve(multiFilter.selections.size());
            for (const auto& item : multiFilter.selections) {
                alternatives.push_back({ { item.field.data(), item.field.size() }, item.key });
            }
            categories = {};
            categoryQuery.field = { "artist", 6 };
            categoryQuery.filter.track_filter = { nullptr, 0 };
            categoryQuery.filter.selections = alternatives.data();
            categoryQuery.filter.selection_count = alternatives.size();
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.size() != 1 || categories.rows[0].second != "Fixture Artist") {
                return failure(__LINE__);
            }

            categories = {};
            categoryQuery.field = { "album", 5 };
            categoryQuery.filter.track_filter = { "Morning", 7 };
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
            categoryQuery.field = { "composer", 8 };
            categoryQuery.filter.track_filter = { "Morning", 7 };
            categoryQuery.filter.selections = nullptr;
            categoryQuery.filter.selection_count = 0;
            if (mc_library_get_related_categories_async(
                    context.Get(), nullptr, &categoryQuery, deliver, &categories, &request) != MC_OK ||
                !ready() || categories.rows.empty()) {
                return failure(__LINE__);
            }
            const mc_category_selection composer { { "composer", 8 }, categories.rows.front().first };
            categories = {};
            categoryQuery.field = { "language", 8 };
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
            categoryQuery.field = { "artist", 6 };
            categoryQuery.filter.track_filter = { nullptr, 0 };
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
            categoryQuery.filter.track_filter = { "Fixture", 7 };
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
                return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && saved.done; });
            };
            auto create = mc_playlist_create_options MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
            create.name = { "Owned scope fixture", 19 };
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
                return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && listed.done; }) && listed.status == MC_OK;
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
            OpenTrackSearch(context, *library, {}, [&](mc_result status, TrackList rows, std::string_view) {
                searchStatus = status; originalTracks = std::move(rows); searchDone = true;
            });
            if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && searchDone; }) ||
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
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && calls == expected; }) && status == MC_OK;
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
                OpenTrackSearch(context, *target, {}, receiveResult(output));
                if (!dispatch(expected)) {
                    return failure(__LINE__);
                }
                (overRemote ? remoteSearchTimes : localSearchTimes).push_back(micros(start));
                searchProfile.Finish();
                const TrackRange fields { 0, 1000, { MC_TRACK_FIELD_ID, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_RATING } };
                ProfilePhase readProfile(sample == 6 ? (overRemote ? "remote_page" : "local_page") : nullptr);
                start = Clock::now();
                const auto readExpected = calls + 1;
                ReadTracks(context, output, fields, receivePage(overRemote ? remotePage : localPage));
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
            auto result = MakeTrackList(overRemote ? *remote : *local, reordered, 3);
            const auto expected = calls + 1;
            ReadTracks(context, result, { 0, 3, { MC_TRACK_FIELD_TITLE } }, receivePage(overRemote ? remotePage : localPage));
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
            auto missing = MakeTrackList(overRemote ? *remote : *local, reordered + 2, 1).Ref(0);
            const auto expected = calls + 1;
            ReadTrack(context, missing, { MC_TRACK_FIELD_TITLE }, receivePage(overRemote ? remotePage : localPage));
            if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && calls == expected; }) ||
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
            ReadTracks(context, tracks, { 0, 2, { MC_TRACK_FIELD_LYRICS } }, receivePage(page));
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
            ReadTracks(context, tracks, { 0, 2, { MC_TRACK_FIELD_GENRE } }, receivePage(page));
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
        const auto emptyRemote = MakeTrackList(*remote, nullptr, 0);
        const auto emptyGenreExpected = calls + 1;
        ReadTracks(context, emptyRemote, { 0, 1, { MC_TRACK_FIELD_GENRE } }, receivePage(remotePage));
        if (!dispatch(emptyGenreExpected) || !remotePage || remotePage.Size() || remotePage.FieldCount() != 1) {
            return failure(__LINE__);
        }
        const auto emptyExpected = calls + 1;
        ReadTracks(context, emptyRemote, {}, receivePage(remotePage));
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
                auto result = MakeTrackList(overRemote ? *remote : *local, edgeIds, 2);
                const auto expected = calls + 1;
                ReadTracks(context, result, { 0, 2, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_RATING } },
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
            SetTrackRating(context, (overRemote ? remoteTracks : localTracks).Ref(0), rating,
                [&](mc_result result, std::string_view) {
                    status = result;
                    ++calls;
                });
            if (!dispatch(expectedRating)) {
                return failure(__LINE__);
            }
            const auto expectedRead = calls + 1;
            ReadTrack(context, (overRemote ? localTracks : remoteTracks).Ref(0),
                { MC_TRACK_FIELD_RATING }, receivePage(localPage));
            if (!dispatch(expectedRead) || localPage.Track(0).Rating() != rating) {
                return failure(__LINE__);
            }
        }

        const std::vector<int64_t> ids(10000, localTracks.Id(0));
        {
            ProfilePhase profile("save_playlist_10000");
            const auto expected = calls + 1;
            SavePlaylistByIds(context, *local, 0, "API Baseline Playlist", ids,
                [&](mc_result result, int64_t id, std::string_view) { status = result; playlist = id; ++calls; });
            if (!dispatch(expected) || playlist <= 0) {
                return failure(__LINE__);
            }
        }
        std::vector<double> localPlaylistTimes, remotePlaylistTimes, queueTimes;
        /* Playback still binds to the app's selected backend. */
        settings->SetString(prefs::keys::RemoteLibraryHostname, loopback.data());
        settings->SetInt(prefs::keys::RemoteLibraryWssPort, server.Port());
        settings->SetInt(prefs::keys::LibraryType, static_cast<int>(LibraryService::Type::Remote));
        const auto appRemote = std::static_pointer_cast<library::RemoteLibraryService>(
            musik::core::library::DefaultRemoteService());
        const auto transport = std::make_shared<TestTransport>();
        transport->state = musik::core::audio::PlaybackState::Stopped;
        /* playback and library completions share the runtime queue in the
        app. wait on that same queue for both instead of pumping a second one. */
        auto& playbackMessages = host;
        /* A remote selection still restores the saved queue from the local library, before dispatch. */
        const std::vector<int64_t> savedIds { ids.front(), ids.front() };
        auto save = std::shared_ptr<library::query::PersistedPlayQueueQuery>(
            library::query::PersistedPlayQueueQuery::Save(savedIds));
        appRemote->EnqueueAndWait(save);
        const auto sessionPrefs = musik::core::Settings::ForComponent(prefs::components::Session);
        sessionPrefs->SetInt(prefs::keys::LastPlayQueueIndex, 1);
        sessionPrefs->SetDouble(prefs::keys::LastPlayQueueTime, 12.5);
        settings->SetBool(prefs::keys::ResumePlaybackOnStartup, false);
        settings->SetBool(prefs::keys::SaveSessionOnExit, true);
        audio::LocalPlaybackService service(playbackMessages, appRemote, transport);
        if (appRemote->GetConnectionState() != LibraryService::ConnectionState::Disconnected ||
            !service.Initialize() || service.Queue().Ids() != savedIds || transport->starts != 0) {
            return failure(__LINE__);
        }
        const auto stoppedTransport = std::make_shared<TestTransport>();
        audio::LocalPlaybackService stoppedRestore(playbackMessages, appRemote, stoppedTransport);
        stoppedRestore.Initialize();
        stoppedRestore.Stop();
        const auto editedTransport = std::make_shared<TestTransport>();
        audio::LocalPlaybackService editedRestore(playbackMessages, appRemote, editedTransport);
        editedRestore.Initialize();
        auto editedPlayback = OpenFixturePlayback(editedRestore);
        const auto editedQueue = editedPlayback.Queue();
        if (!editedQueue || editedPlayback.Remove(*editedQueue, 0) != MC_OK) return failure(__LINE__);

        appRemote->Connect();
        std::shared_ptr<const Library> playbackLibrary;
        if (!AwaitTestHost(host, [&] { return bool(playbackLibrary = OpenFixtureLibrary(LibraryService::Type::Remote)); })) {
            return failure(__LINE__);
        }
        TrackList queueTracks;
        const auto queueExpected = calls + 1;
        OpenPlaylist(context, *playbackLibrary, playlist, receiveResult(queueTracks));
        if (!dispatch(queueExpected)) {
            return failure(__LINE__);
        }
        if (!AwaitTestHost(host, [&] {
            playbackMessages.Dispatch();
            return transport->starts == 1;
        }) || service.Queue().CurrentIndex() != 1 || transport->position != 12.5 ||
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
        auto playback = OpenFixturePlayback(service);
        for (unsigned sample = 0; sample < 7; ++sample) {
            for (bool overRemote : { false, true }) {
                ProfilePhase profile(sample == 6 ? (overRemote ? "remote_playlist_10000" : "local_playlist_10000") : nullptr);
                const auto start = Clock::now();
                const auto expected = calls + 1;
                OpenPlaylist(context, overRemote ? *remote : *local, playlist, receiveResult(overRemote ? remoteTracks : localTracks));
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
        DeletePlaylist(context, *remote, playlist,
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
        OpenTrackSearch(context, *playbackLibrary, {}, receiveResult(startupTracks));
        if (!dispatch(startupExpected) || startupTracks.Size() < 3) {
            return failure(__LINE__);
        }
        const int64_t startupIds[] { startupTracks.Id(0), startupTracks.Id(1), startupTracks.Id(2) };
        mc_track_list* startupRaw = nullptr;
        if (mc_library_make_track_list(playbackLibrary->Get(), startupIds, std::size(startupIds), &startupRaw) != MC_OK) {
            return failure(__LINE__);
        }
        TrackList startup(startupRaw);
        const auto setTrack = [](audio::LocalPlaybackService& playback, int64_t id) {
            playback.Queue().RestoreEntries(std::span(&id, 1), playback.Queue().QueueVersion());
        };
        /* local playback reads metadata through the service and caches the snapshot. */
        {
            auto localTransport = std::make_shared<TestTransport>();
            auto& localMessages = library::DefaultLocalService()->GetMessageQueue();
            audio::LocalPlaybackService localPlayback(localMessages, library::DefaultLocalService(), localTransport);
            setTrack(localPlayback, startupIds[0]);
            std::optional<api::Track> first;
            localPlayback.Queue().ResolveTrack(0, {}, [&](const api::Track& track) { first = track; });
            if (!AwaitTestHost(host, [&] { return first.has_value(); })) return failure(__LINE__);
            const auto second = localPlayback.GetTrack(0);
            if (!first || !second || first->Id() != startupIds[0] || !first->SameSnapshot(*second) || !first->Title().data()) {
                return failure(__LINE__);
            }

            /* Hold a cold SQLite lookup while another thread replaces the queue. */
            setTrack(localPlayback, startupIds[1]);
            struct Gate {
                std::promise<void> entered;
                std::promise<void> release;
                bool held = false;
            } gate;
            auto* db = library::DefaultLocalService()->GetConnection().NativeHandle();
            sqlite3_trace_v2(db, SQLITE_TRACE_STMT, [](unsigned, void* data, void* statement, void*) {
                auto& gate = *static_cast<Gate*>(data);
                if (!gate.held && std::strstr(sqlite3_sql(static_cast<sqlite3_stmt*>(statement)), "t.bpm")) {
                    gate.held = true;
                    gate.entered.set_value();
                    gate.release.get_future().wait();
                }
                return 0;
            }, &gate);
            std::optional<api::Track> stale;
            bool metadataCompleted = false;
            auto observed = library::DefaultLocalService()->QueryCompleted.Subscribe([&](db::IQuery* query) {
                metadataCompleted |= query->Name() == library::query::TrackMetadataQuery::kQueryName;
            });
            localPlayback.Queue().ResolveTrack(0, {}, [&](const api::Track& track) { stale = track; });
            const auto deadline = std::chrono::seconds(2);
            const bool entered = gate.entered.get_future().wait_for(deadline) == std::future_status::ready;
            auto editQueue = std::async(std::launch::async, [&] { setTrack(localPlayback, startupIds[0]); });
            const bool edited = editQueue.wait_for(deadline) == std::future_status::ready;
            gate.release.set_value();
            editQueue.get();
            const bool completed = AwaitTestHost(host, [&] { return metadataCompleted; });
            sqlite3_trace_v2(db, 0, nullptr, nullptr);
            if (!entered || !edited || !completed || stale) return failure(__LINE__);
            observed.Reset();

            /* An edit during Start must preserve the occurrence that actually started. */
            std::promise<void> starting, editing;
            auto startingGate = starting.get_future();
            auto editingGate = editing.get_future();
            const auto origin = localPlayback.Queue().TrackLibrary();
            auto prepend = std::async(std::launch::async, [&] {
                if (startingGate.wait_for(deadline) != std::future_status::ready) return;
                editing.set_value();
                localPlayback.Queue().Insert(origin, std::span(startupIds).subspan(1, 1), MC_PLAYBACK_TRACK_PREPEND);
            });
            localTransport->onStart = [&] {
                starting.set_value();
                editingGate.get();
            };
            localPlayback.Play(0);
            const bool started = AwaitTestHost(host, [&] { return localTransport->starts == 1; });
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
        if (!AwaitTestHost(host, [&] { return transport->starts == startupCount + 1; })) {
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
        transport->StreamEvent.Publish(musik::core::audio::StreamState::Playing, transport->Uri());
        playbackMessages.Dispatch();
        {
            std::lock_guard lock(gateMutex);
            returned = true;
            gateChanged.notify_all();
        }
        release.join();
        if (!receivedMetadata || !releasedWithoutTimeout) {
            return failure(__LINE__);
        }
        if (!AwaitTestHost(host,
                [&] {
                    playbackMessages.Dispatch();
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
        transport->StreamEvent.Publish(audio::StreamState::Playing, transport->Uri());
        if (!AwaitTestHost(host, [&] {
            playbackMessages.Dispatch();
            return !transport->preparedUri.empty();
        })) return failure(__LINE__);
        transport->position = 0;
        const auto beforePrevious = transport->starts;
        if (!service.Previous() || transport->starts != beforePrevious + 1 ||
            service.Queue().CurrentIndex() != 0) return failure(__LINE__);
        service.Stop();
        transport->PlaybackEvent.Publish(musik::core::audio::PlaybackState::Stopped);
        playbackMessages.Dispatch();
        playbackMessages.Dispatch();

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
                    !AwaitTestHost(host,
                        [&] {
                            playbackMessages.Dispatch();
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
                const bool expired = AwaitTestHost(host, [&] { return marker.delivered; });
                playbackMessages.Unregister(&marker);
                if (!expired) {
                    return failure(__LINE__);
                }
            }
            const auto expectedStarts = beforeStarts + (scenario == 1 ? 1 : 0);
            if (!server.ReleaseHeld(false) ||
                !AwaitTestHost(host,
                    [&] {
                        playbackMessages.Dispatch();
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
            !AwaitTestHost(host, [&] {
                playbackMessages.Dispatch();
                return lateMetadata;
            }) || transport->starts != startsBeforeMove ||
            playback.PlayQueueEntry(*queueBeforeMove, 1) != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }

        /* restoring a position must seek the new stream after its metadata arrives. */
        server.HoldMetadata(startupIds[1]);
        setTrack(service, startupIds[1]);
        const auto beforePrepare = transport->starts;
        const auto beforePosition = transport->position;
        service.Prepare(0, 17.5);
        if (!server.WaitForHeldReply() || transport->position != beforePosition || transport->starts != beforePrepare ||
            !server.ReleaseHeld(false) || !AwaitTestHost(host, [&] {
                playbackMessages.Dispatch();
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
            setTrack(destroyed, startupIds[1]);
            destroyed.Play(0);
            if (!server.WaitForHeldReply()) {
                return failure(__LINE__);
            }
        }
        const auto destroyedStarts = destroyedTransport->starts;
        if (!server.ReleaseHeld(false) ||
            !AwaitTestHost(host, [&] { playbackMessages.Dispatch(); return lateMetadata; }) ||
            destroyedTransport->starts != destroyedStarts)
        {
            return failure(__LINE__);
        }
        metadataObserver.Reset();
        settings->SetInt(prefs::keys::PlaybackTrackQueryTimeoutMs, 30000);
        transport->PlaybackEvent.Publish(musik::core::audio::PlaybackState::Stopped);
        playbackMessages.Dispatch();
        playbackMessages.Dispatch();

        /* A lost library must clear a buffering track even without a stop event. */
        unsigned trackChanges = 0;
        const auto bufferingStart = transport->starts;
        const std::vector trackEvents { MC_PLAYBACK_CHANGED_TRACK };
        if (playback.SetChangedCallback(
                [](void* data, mc_playback_event) {
                    ++*static_cast<unsigned*>(data);
                },
                &trackChanges, trackEvents) != MC_OK ||
            playback.Play(queueTracks, 0) != MC_OK ||
            !AwaitTestHost(host,
                [&] {
                    playbackMessages.Dispatch();
                    return transport->starts == bufferingStart + 1;
                }))
        {
            return failure(__LINE__);
        }
        transport->state = musik::core::audio::PlaybackState::Stopped;
        transport->stream = musik::core::audio::StreamState::Buffering;
        transport->StreamEvent.Publish(musik::core::audio::StreamState::Buffering, transport->Uri());
        playbackMessages.Dispatch();
        playbackMessages.Dispatch();
        if (trackChanges != 1 || !playback.CurrentTrack()) {
            return failure(__LINE__);
        }
        appRemote->Disconnect();
        service.InvalidateDisconnectedLibrary();
        playbackMessages.Dispatch();
        playbackMessages.Dispatch();
        if (trackChanges != 2 || playback.CurrentTrack() || service.GetPlaying()) {
            return failure(__LINE__);
        }
        playback.SetChangedCallback(nullptr);

        /* Hold a reply across disconnect and reconnect before opening the replacement library. */
        TrackList lateTracks;
        const auto lateExpected = calls + 1;
        OpenTrackSearch(context, *remote, { kHeldSearch }, receiveResult(lateTracks));
        if (!server.WaitForHeldReply() || session.Disconnect() != MC_OK || !connect() ||
            !server.ReleaseHeld(false) ||
            !AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && calls == lateExpected; }) ||
            status != MC_ERROR_IO || lateTracks)
        {
            return failure(__LINE__);
        }

        /* A retained result must stay bound to the connection that produced it. */
        const auto staleExpected = calls + 1;
        ReadTracks(context, remoteTracks, { 0, 1, { MC_TRACK_FIELD_TITLE } }, receivePage(remotePage));
        if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && calls == staleExpected; }) ||
            status != MC_ERROR_IO || remotePage)
        {
            return failure(__LINE__);
        }

        const auto staleWriteExpected = calls + 1;
        SetTrackRating(context, remoteTracks.Ref(0), 0,
            [&](mc_result result, std::string_view) {
                status = result;
                ++calls;
            });
        if (!AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && calls == staleWriteExpected; }) ||
            status != MC_ERROR_IO)
        {
            return failure(__LINE__);
        }

        const auto newLibrary = session.OpenLibrary();
        const auto newExpected = calls + 1;
        OpenTrackSearch(context, newLibrary, {}, receiveResult(remoteTracks));
        if (!dispatch(newExpected) || !remoteTracks) {
            return failure(__LINE__);
        }
        return context.Shutdown() == MC_OK;
    }
    /* keep protocol rejection distinct from a network failure and preserve
    callback-scoped version details even if the caller releases the session. */
    bool checkConfiguredRemotes() {
        using namespace musik::core;
        using namespace musik::core::api;
        namespace backend = musik::core::library::backend;
        Server home(true, {}, {}, false, true, {}, {}, "home-key");
        Server studio(true, {}, {}, false, true, {}, {}, "studio-key", 20);
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_LIBRARY;
        options.flags = MC_CONTEXT_START_LOCAL;
        Context context(options);
        backend::ConfiguredLibraries* catalog = nullptr;
        if (backend::GetConfiguredLibraries(context.Get(), catalog) != MC_OK || !catalog) {
            return failure(__LINE__);
        }
        const auto add = [&](const char* id, const Server& server, const char* password) {
            const auto settings = nlohmann::json {
                { "host", "127.0.0.1" }, { "websocket_port", server.Port() }, { "password", password }
            };
            return catalog->Configure({ id, "Remote library", backend::RemoteFactoryId, settings.dump() });
        };
        if (add("home", home, "home-key") != MC_OK || add("studio", studio, "studio-key") != MC_OK ||
            add("home", studio, "studio-key") != MC_ERROR_BUSY)
        {
            return failure(__LINE__);
        }
        std::vector<std::string> ids;
        catalog->Enumerate([&](const auto& id, const auto&, const auto&) { ids.push_back(id); });
        if (ids != std::vector<std::string> { "home", "local", "remote", "studio" }) {
            return failure(__LINE__);
        }
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        const auto connect = [&](const char* id, library::Library::Shared& view) {
            backend::OpenLibraryInstance* opened = nullptr;
            if (catalog->Open(id, opened) != MC_OK || !opened->RemoteSession()) {
                return false;
            }
            std::optional<mc_result> result;
            mc_request_id request = 0;
            const auto receive = [](mc_result status, mc_remote_state, const mc_error*, void* data) {
                *static_cast<std::optional<mc_result>*>(data) = status;
            };
            return mc_remote_session_connect_async(context.Get(), opened->RemoteSession(), receive, &result,
                &request) == MC_OK && wait([&] { return result.has_value(); }) && *result == MC_OK &&
                catalog->OpenView(id, view) == MC_OK;
        };
        library::Library::Shared first, second;
        if (!connect("home", first) || !connect("studio", second) || first->SameLibrary(*second)) {
            return failure(__LINE__);
        }
        library::Library::Shared sibling;
        backend::OpenLibraryInstance* invalid = nullptr;
        if (catalog->Configure({ "invalid", "Remote library", backend::RemoteFactoryId,
                R"({"host":"127.0.0.1","websocket_port":65536})" }) != MC_OK ||
            catalog->Open("invalid", invalid) != MC_ERROR_INVALID_ARGUMENT || invalid ||
            catalog->OpenView("home", sibling) != MC_OK || !sibling->SameLibrary(*first))
        {
            return failure(__LINE__);
        }
        api::Library homeView(new mc_library { first }), studioView(new mc_library { second });
        homeView.SelectSources({ 1 });
        studioView.SelectSources({ 2 });
        std::optional<mc_result> homeStatus, studioStatus;
        TrackList studioResult, savedHome;
        OpenTrackSearch(context, homeView, {}, [&](mc_result status, TrackList list, std::string_view) {
            homeStatus = status;
            savedHome = std::move(list);
        });
        if (!wait([&] { return homeStatus.has_value(); }) || *homeStatus != MC_OK || savedHome.Size() != 2) {
            return failure(__LINE__);
        }
        homeStatus.reset();
        OpenTrackSearch(context, homeView, { kHeldSearch }, [&](mc_result status, TrackList, std::string_view) {
            homeStatus = status;
        });
        OpenTrackSearch(context, studioView, { kHeldSearch }, [&](mc_result status, TrackList list, std::string_view) {
            studioStatus = status;
            studioResult = std::move(list);
        });
        backend::OpenLibraryInstance* opened = nullptr;
        if (!home.WaitForHeldReply() || !studio.WaitForHeldReply() || catalog->Select("studio", context.Get()) != MC_OK ||
            catalog->Open("home", opened) != MC_OK || mc_remote_session_disconnect(opened->RemoteSession()) != MC_OK ||
            !wait([&] { return homeStatus.has_value(); }) || *homeStatus == MC_OK || studioStatus)
        {
            return failure(__LINE__);
        }
        library::Library::Shared reconnected;
        if (!connect("home", reconnected) || first->SameLibrary(*reconnected) || !home.ReleaseHeld(false) ||
            !home.WaitForReleasedReply() || !studio.ReleaseHeld(false) || !wait([&] { return studioStatus.has_value(); }) ||
            *studioStatus != MC_OK || studioResult.Size() != 2 || savedHome.Id(0) != studioResult.Id(0) || savedHome.AlbumDurationSeconds(0) != 10 || studioResult.AlbumDurationSeconds(0) != 20)
        {
            return failure(__LINE__);
        }
        homeStatus.reset();
        OpenTrackSearch(context, homeView, {}, [&](mc_result status, TrackList, std::string_view) {
            homeStatus = status;
        });
        if (!wait([&] { return homeStatus.has_value(); }) || *homeStatus == MC_OK ||
            sibling->GetScopeState()->Capture()->SourceIds().has_value())
        {
            return failure(__LINE__);
        }
        api::Library fresh(new mc_library { reconnected });
        homeStatus.reset();
        OpenTrackSearch(context, fresh, { kHeldSearch }, [&](mc_result status, TrackList, std::string_view) {
            homeStatus = status;
        });
        if (!home.WaitForHeldReply() || catalog->Close("home") != MC_OK ||
            !wait([&] { return homeStatus.has_value(); }) || *homeStatus == MC_OK ||
            !second->Matches(second->Service().get()) || savedHome.Id(0) != 42 ||
            studioView.GetScope().Get()->sources->ids[0] != 2)
        {
            return failure(__LINE__);
        }
        library::Library::Shared reopened;
        return connect("home", reopened) && reopened->ConfiguredId() == first->ConfiguredId() &&
            first->ConfiguredId() == "home" && !reopened->SameLibrary(*reconnected);
    }
    bool checkRemoteVersions() {
        using namespace musik::core;
        using namespace musik::core::api;
        runtime::MessageQueue host;
        Context context(TestHostOptions(host));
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
            auto options = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
            options.host = { "127.0.0.1", 9 };
            options.websocket_port = server.Port();
            auto session = std::make_unique<RemoteSession>(options);
            std::optional<mc_result> status;
            mc_remote_state finalState = MC_REMOTE_DISCONNECTED;
            mc_remote_state observedState = MC_REMOTE_DISCONNECTED;
            std::string message;
            unsigned completions = 0;
            if (session->SetCallback(context, [&](mc_remote_state state) { observedState = state; }) != MC_OK) {
                return failure(__LINE__);
            }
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
            auto options = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
            options.host = { "127.0.0.1", 9 };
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
        Server compatible(false, {}, required + ".999");
        auto options = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
        options.host = { "127.0.0.1", 9 };
        options.websocket_port = compatible.Port();
        RemoteSession session(options);
        std::optional<mc_result> status;
        session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { status = result; });
        return wait([&] { return status.has_value(); }) && status == MC_OK && session.State() == MC_REMOTE_CONNECTED;
    }

    bool checkPlaylistInsertion(const std::function<mc_result(const mc_library_request&)>& submit,
        musik::core::db::Connection& db)
    {
        using namespace musik::core::db;
        constexpr int64_t playlist = 987657;
        const int64_t abc[] { 987661, 987662, 987663 };
        const int64_t x = 987664;
        const auto append = [&](const int64_t* tracks, size_t count, int32_t offset) {
            const mc_library_append_playlist payload { .id = playlist, .tracks = tracks, .count = count,
                .offset = offset };
            return submit(musik::core::library::BackendRequest(MC_LIBRARY_OPERATION_APPEND_PLAYLIST, payload));
        };
        if (db.Execute("INSERT INTO playlists (id,name) VALUES (987657,'Order')") != Okay ||
            db.Execute("INSERT INTO tracks (id,external_id,visible) VALUES "
                "(987661,'A',1),(987662,'B',1),(987663,'C',1),(987664,'X',1)") != Okay ||
            append(abc, 3, 0) != MC_OK)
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
        const size_t firstRow = 0;
        const mc_library_playlist_rows remove { .id = playlist, .rows = &firstRow, .count = 1 };
        if (submit(musik::core::library::BackendRequest(MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS, remove)) != MC_OK ||
            append(&x, 1, 1) != MC_OK || !orderIs("B,X,C"))
        {
            return failure(__LINE__);
        }

        /* hidden and unresolved rows stay in order but do not consume visible offsets. */
        const int64_t duplicates[] { abc[0], abc[0] };
        if (db.Execute("INSERT INTO playlist_tracks (playlist_id,track_external_id,source_id,sort_order) "
                "VALUES (987657,'hidden-fixture',0,1),(987657,'unresolved',0,1)") != Okay ||
            append(duplicates, 2, 1) != MC_OK ||
            !orderIs("B,hidden-fixture,unresolved,A,A,X,C"))
        {
            return failure(__LINE__);
        }

        const int64_t invalid[] { x, INT64_MAX };
        if (append(invalid, 2, 0) == MC_OK ||
            !orderIs("B,hidden-fixture,unresolved,A,A,X,C"))
        {
            return failure(__LINE__);
        }

        /* normalize exhausted 64-bit sort keys, then append past the visible end. */
        if (db.Execute("UPDATE playlist_tracks SET sort_order=9223372036854775807 "
                "WHERE playlist_id=987657 AND track_external_id='C'") != Okay ||
            append(&x, 1, -1) != MC_OK ||
            append(abc, 1, INT32_MAX) != MC_OK ||
            !orderIs("B,hidden-fixture,unresolved,A,A,X,C,X,A"))
        {
            return failure(__LINE__);
        }
        return true;
    }

    /* cancellation releases the transport slot before the old reply arrives. */
    bool checkLibraryHostReadCancellation(musik::core::api::Context& context,
        musik::core::runtime::MessageQueue& host)
    {
        using namespace musik::core;
        using namespace musik::core::api;

        Server server(true, {}, {}, false, true);
        auto options = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
        options.host = { "127.0.0.1", 9 };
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
        OpenTrackSearch(context, remoteLibrary, {}, [&](mc_result status, TrackList result, std::string_view) {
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
        OpenTrackSearch(context, remoteLibrary, { kHeldSearch }, [&](mc_result status, TrackList, std::string_view) {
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
        OpenTrackSearch(context, remoteLibrary, {}, [&](mc_result status, TrackList, std::string_view) {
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

        auto local = musik::core::library::DefaultLocalService();
        struct PluginRequests {
            std::mutex mutex;
            bool stopping = false;
        } searchAdmission, first, second;
        const mc_library hostedLibrary { ffi::CreateLibrary(local) };
        const auto stopRequests = [&](PluginRequests& owner) {
            {
                std::lock_guard lock(owner.mutex);
                owner.stopping = true;
            }
            ffi::cancel_owned_requests(*context.Get(), &owner);
        };
        const auto submitOwned = [&](PluginRequests& owner, const mc_library* library,
            const mc_library_request* query, mc_library_query_completion_fn done, void* data, mc_request_id* id) -> mc_result {
            std::lock_guard lock(owner.mutex);
            if (owner.stopping) {
                *id = 0;
                return MC_ERROR_CANCELLED;
            }
            return ffi::submit_library_operation(context.Get(), library, query, done, data, id, &owner);
        };
        const auto runTyped = [&](const mc_library_request& query,
            std::function<void(const mc_library_query_result&)> receive = {}) -> mc_result {
            struct Completion {
                std::function<void(const mc_library_query_result&)> receive;
                std::optional<mc_result> status;
            } pending { std::move(receive), {} };
            mc_request_id request = 0;
            const auto admitted = submitOwned(first, &hostedLibrary, &query,
                [](mc_result status, const mc_library_query_result* result, const mc_error*, void* data) {
                    auto& pending = *static_cast<Completion*>(data);
                    if (result && pending.receive) {
                        pending.receive(*result);
                    }
                    pending.status = status;
                }, &pending, &request);
            if (admitted != MC_OK) {
                return admitted;
            }
            if (!wait([&] { return pending.status.has_value(); })) {
                stopRequests(first);
                return MC_ERROR_INTERNAL;
            }
            return *pending.status;
        };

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
        /* rejected replacement must neither report success nor rename the
        source-owned playlist after its contents fail validation. */
        if (fixtureDb.Execute("INSERT INTO playlists (id, name, source_id) VALUES (987655, 'Keep title', 7)") !=
            db::Okay)
        {
            return failure(__LINE__);
        }
        const int64_t mismatchedId = 987654;
        const mc_library_save_playlist badSave {
            .id = 987655, .name = { "Wrong title", 11 }, .tracks = &mismatchedId, .count = 1,
        };
        const mc_library_rename_playlist missing { .id = 987656, .name = { "Missing", 7 } };
        if (runTyped(library::BackendRequest(MC_LIBRARY_OPERATION_SAVE_PLAYLIST, badSave)) != MC_ERROR_INVALID_ARGUMENT ||
            runTyped(library::BackendRequest(MC_LIBRARY_OPERATION_RENAME_PLAYLIST, missing)) != MC_ERROR_NOT_FOUND)
        {
            return failure(__LINE__);
        }
        {
            db::Statement unchanged("SELECT name FROM playlists WHERE id=987655", fixtureDb);
            if (unchanged.Step() != db::Row || std::string(unchanged.ColumnText(0)) != "Keep title") {
                return failure(__LINE__);
            }
        }
        if (!checkPlaylistInsertion([&](const auto& query) { return runTyped(query); }, fixtureDb)) {
            return failure(__LINE__);
        }
        const mc_string_view externalId { "hidden-fixture", 14 };
        const mc_string_view titleField { MC_TRACK_FIELD_TITLE, sizeof(MC_TRACK_FIELD_TITLE) - 1 };
        auto hiddenRange = mc_track_range MC_TRACK_RANGE_DEFAULT;
        hiddenRange.fields = &titleField;
        hiddenRange.field_count = 1;
        hiddenRange.limit = 1;
        const auto readsHidden = [&](mc_track_list* tracks) {
            mc_track_page* page = nullptr;
            const mc_library_read_track_list payload { tracks, hiddenRange, true };
            const auto status = runTyped(library::BackendRequest(MC_LIBRARY_OPERATION_READ_TRACK_LIST, payload),
                [&](const auto& result) { page = static_cast<mc_track_page*>(result.payload); });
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
        const mc_library_external_ids lookup { .ids = &externalId, .count = 1 };
        auto lookupQuery = library::BackendRequest(MC_LIBRARY_OPERATION_RESOLVE_EXTERNAL_IDS, lookup);
        lookupQuery.scope = &scope;
        if (runTyped(lookupQuery, [&](const auto& result) { hiddenRaw = static_cast<mc_track_list*>(result.payload); }) != MC_OK ||
            !hiddenRaw || !readsHidden(hiddenRaw))
        {
            return failure(__LINE__);
        }
        const int64_t hiddenId = 987654;
        hiddenRaw = nullptr;
        if (mc_library_make_track_list(&hostedLibrary, &hiddenId, 1, &hiddenRaw) != MC_OK ||
            !hiddenRaw || !readsHidden(hiddenRaw))
        {
            return failure(__LINE__);
        }
        auto payload = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
        auto& search = payload.options;
        const auto submitSearch = [&](const mc_library_scope* selection, mc_track_list*& output, bool stop = false) {
            auto envelope = library::BackendRequest(MC_LIBRARY_OPERATION_TRACK_SEARCH, payload);
            envelope.scope = selection;
            struct Completion {
                mc_track_list*& output;
                std::optional<mc_result> status;
                unsigned calls = 0;
            } completed { output, {} };
            mc_request_id request = 0;
            const auto admitted = submitOwned(searchAdmission, &hostedLibrary, &envelope,
                [](mc_result status, const mc_library_query_result* result, const mc_error*, void* data) {
                    auto& completed = *static_cast<Completion*>(data);
                    completed.output = result ? static_cast<mc_track_list*>(result->payload) : nullptr;
                    completed.status = status;
                    ++completed.calls;
                }, &completed, &request);
            if (admitted != MC_OK) {
                return admitted;
            }
            if (stop) {
                stopRequests(searchAdmission);
                if (completed.calls != 1 || context.Dispatch() != MC_OK || completed.calls != 1) {
                    return static_cast<mc_result>(MC_ERROR_INTERNAL);
                }
                return *completed.status;
            }
            const bool delivered = AwaitTestHost(host, [&] {
                return context.Dispatch() == MC_OK && completed.status.has_value();
            });
            if (!delivered) {
                ffi::cancel_owned_requests(*context.Get(), &searchAdmission);
                return static_cast<mc_result>(MC_ERROR_INTERNAL);
            }
            return *completed.status;
        };
        mc_track_list* scoped = nullptr;
        if (submitSearch(&scope, scoped) != MC_OK ||
            !scoped || mc_track_list_get_count(scoped) != 0)
        {
            return failure(__LINE__);
        }
        mc_track_list_destroy(&scoped);
        if (submitSearch(nullptr, scoped) != MC_OK ||
            !scoped || !mc_track_list_get_count(scoped))
        {
            return failure(__LINE__);
        }
        mc_track_list_destroy(&scoped);
        payload.limit = 1;
        if (submitSearch(nullptr, scoped) != MC_OK || !scoped || mc_track_list_get_count(scoped) != 1) {
            mc_track_list_destroy(&scoped);
            return failure(__LINE__);
        }
        mc_track_list_destroy(&scoped);
        payload.limit = -1;
        search.filter.track_filter = { "Hidden fixture", 14 };
        mc_track_list* searchResult = nullptr;
        if (submitSearch(nullptr, searchResult) != MC_OK ||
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
        if (submitSearch(&scope, searchResult) !=
                MC_ERROR_INVALID_ARGUMENT || searchResult)
        {
            return failure(__LINE__);
        }
        mc_category_selection invalidSelection {
            .field = { "artist", 6 },
            .key = -1,
        };
        search.filter.selections = &invalidSelection;
        search.filter.selection_count = 1;
        if (submitSearch(nullptr, searchResult) != MC_ERROR_INVALID_ARGUMENT ||
            searchResult)
        {
            return failure(__LINE__);
        }
        invalidSelection.key = 0;
        invalidSelection.field = { nullptr, 6 };
        if (submitSearch(nullptr, searchResult) != MC_ERROR_INVALID_ARGUMENT ||
            searchResult)
        {
            return failure(__LINE__);
        }
        host.Dispatch();
        if (submittedSearches) return failure(__LINE__);
        searchObserver.Reset();

        search.filter = mc_library_filter MC_LIBRARY_FILTER_DEFAULT;
        const auto settled = submitSearch(nullptr, searchResult, true);
        mc_track_list_destroy(&searchResult);
        if ((settled != MC_OK && settled != MC_ERROR_CANCELLED) ||
            submitSearch(nullptr, searchResult) != MC_ERROR_CANCELLED || searchResult)
        {
            return failure(__LINE__);
        }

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
        const bool sameOrigin = mc_track_list_belongs_to(sameIdFromPeer, &hostedLibrary);
        mc_track_list_destroy(&sameIdFromPeer);
        if (sameOrigin) {
            return failure(__LINE__);
        }
        hiddenRaw = nullptr;
        mc_track_ref* hiddenTrack = nullptr;
        mc_library* localOrigin = nullptr;
        if (mc_library_make_track_list(&hostedLibrary, &hiddenId, 1, &hiddenRaw) != MC_OK ||
            mc_track_list_get_ref(hiddenRaw, 0, &hiddenTrack) != MC_OK ||
            mc_track_ref_get_library(hiddenTrack, &localOrigin) != MC_OK ||
            !mc_track_list_belongs_to(hiddenRaw, &hostedLibrary) ||
            mc_track_list_get_count(hiddenRaw) != 1 || mc_track_list_get_id(hiddenRaw, 0) != hiddenId ||
            !mc_track_ref_belongs_to(hiddenTrack, &hostedLibrary) || mc_track_ref_get_id(hiddenTrack) != hiddenId)
        {
            return failure(__LINE__);
        }
        mc_track_list_destroy(&hiddenRaw);
        mc_track_ref_destroy(&hiddenTrack);
        remoteLibrary.SelectSources({});
        if (mc_library_set_scope(localOrigin, &emptyScope) != MC_OK) {
            return failure(__LINE__);
        }
        struct SdkArtwork {
            std::string bytes;
            std::thread::id callbackThread;
            mc_result status = MC_ERROR_INTERNAL;
            unsigned callbacks = 0;
            bool hasError = false;
            bool hasImage = false;
        } sdkLocalArtwork, sdkRemoteArtwork, sdkMissingArtwork, sdkShortArtwork, sdkCanceledArtwork;
        const auto receiveSdkArtwork = [](mc_result status, mc_byte_view bytes, const mc_error* error, void* user) {
            auto& output = *static_cast<SdkArtwork*>(user);
            output.callbackThread = std::this_thread::get_id();
            output.status = status;
            output.hasError = error && mc_error_get_code(error) == status;
            output.hasImage = bytes.data || bytes.length;
            if (bytes.data && bytes.length) {
                output.bytes.assign(reinterpret_cast<const char*>(bytes.data), bytes.length);
            }
            ++output.callbacks;
        };
        const auto waitForSdkArtwork = [&](const SdkArtwork& artwork, mc_result status, std::string_view bytes) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && artwork.callbacks > 0; }) &&
                artwork.callbacks == 1 && artwork.callbackThread == std::this_thread::get_id() &&
                artwork.status == status && artwork.hasError == (status != MC_OK) &&
                artwork.hasImage == (status == MC_OK) && artwork.bytes == bytes;
        };
        const auto readSdkArtwork = [&](const mc_library* origin, int64_t id, SdkArtwork& output,
            mc_result status, std::string_view bytes)
        {
            mc_request_id request = 0;
            return mc_library_read_thumbnail_async(context.Get(), origin, id, receiveSdkArtwork, &output, &request) == MC_OK &&
                request != 0 && output.callbacks == 0 && waitForSdkArtwork(output, status, bytes);
        };
        if (!readSdkArtwork(localOrigin, hiddenId, sdkLocalArtwork, MC_OK, "local artwork") ||
            !readSdkArtwork(remoteLibrary.Get(), hiddenId, sdkRemoteArtwork, MC_OK, "remote artwork") ||
            !readSdkArtwork(remoteLibrary.Get(), 987656, sdkMissingArtwork, MC_ERROR_NOT_FOUND, "") ||
            !readSdkArtwork(remoteLibrary.Get(), 987657, sdkShortArtwork, MC_ERROR_IO, ""))
        {
            return failure(__LINE__);
        }
        mc_request_id sdkArtworkRequest = 0;
        if (mc_library_read_thumbnail_async(context.Get(), remoteLibrary.Get(), 987655, receiveSdkArtwork,
                &sdkCanceledArtwork, &sdkArtworkRequest) != MC_OK || sdkArtworkRequest == 0 ||
            !server.WaitForArtworkRequest() || mc_request_cancel(context.Get(), sdkArtworkRequest) != MC_OK ||
            !waitForSdkArtwork(sdkCanceledArtwork, MC_ERROR_CANCELLED, ""))
        {
            return failure(__LINE__);
        }
        SdkArtwork localArtwork, remoteArtwork, shortArtwork, interruptedArtwork;
        const auto submitArtwork = [&](PluginRequests& owner, const mc_library* origin, int64_t id,
            SdkArtwork& output) {
            const auto query = library::BackendRequest(MC_LIBRARY_OPERATION_READ_THUMBNAIL, id);
            mc_request_id request = 0;
            return submitOwned(owner, origin, &query,
                [](mc_result status, const mc_library_query_result* result, const mc_error* error, void* data) {
                    auto& output = *static_cast<SdkArtwork*>(data);
                    output.callbackThread = std::this_thread::get_id();
                    output.status = status;
                    output.hasError = error && mc_error_get_code(error) == status;
                    if (const auto* bytes = result ? static_cast<const mc_byte_view*>(result->payload) : nullptr) {
                        output.hasImage = bytes->data && bytes->length;
                        output.bytes.assign(reinterpret_cast<const char*>(bytes->data), bytes->length);
                    }
                    ++output.callbacks;
                }, &output, &request);
        };
        if (submitArtwork(first, localOrigin, hiddenId, localArtwork) != MC_OK ||
            !waitForSdkArtwork(localArtwork, MC_OK, "local artwork") ||
            submitArtwork(first, remoteLibrary.Get(), hiddenId, remoteArtwork) != MC_OK ||
            !waitForSdkArtwork(remoteArtwork, MC_OK, "remote artwork") ||
            submitArtwork(first, remoteLibrary.Get(), 987657, shortArtwork) != MC_OK ||
            !waitForSdkArtwork(shortArtwork, MC_ERROR_IO, ""))
        {
            return failure(__LINE__);
        }
        PluginRequests interrupted;
        if (submitArtwork(interrupted, remoteLibrary.Get(), 987655, interruptedArtwork) != MC_OK ||
            !server.WaitForArtworkRequest())
        {
            stopRequests(interrupted);
            return failure(__LINE__);
        }
        stopRequests(interrupted);
        if (!waitForSdkArtwork(interruptedArtwork, MC_ERROR_CANCELLED, "") ||
            submitArtwork(interrupted, localOrigin, hiddenId, localArtwork) != MC_ERROR_CANCELLED ||
            localArtwork.callbacks != 1)
        {
            return failure(__LINE__);
        }
        mc_library_destroy(&localOrigin);

        /* duplicate and absent playlist entries must count only rows actually removed. */
        const mc_library_playlist_entry entries[] {
            { .external_id = externalId, .position = 0 },
            { .external_id = externalId, .position = 0 },
        };
        auto remove = mc_library_remove_playlist_entries { .id = 987654, .entries = entries, .count = 2 };
        int64_t removed = -1;
        const auto collectRemoved = [&](const auto& result) { removed = *static_cast<const int64_t*>(result.payload); };
        if (runTyped(library::BackendRequest(MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES, remove), collectRemoved) != MC_OK ||
            removed != 1)
        {
            return failure(__LINE__);
        }
        remove.count = 1;
        if (runTyped(library::BackendRequest(MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES, remove), collectRemoved) != MC_OK ||
            removed != 0)
        {
            return failure(__LINE__);
        }
        if (fixtureDb.Execute("DELETE FROM tracks WHERE id=987654") != db::Okay) {
            return failure(__LINE__);
        }

        /* only registered queries run; malformed input and forged SQL never reach the database. */
        std::string response;
        unsigned callbacks = 0;
        const auto invoke = [&](std::string_view input) -> mc_result {
            try {
                auto query = library::QueryRegistry::CreateLocalQueryFor(std::string(input), local);
                if (!query) {
                    return MC_ERROR_UNSUPPORTED;
                }
                response = query->SerializeQuery();
                ++callbacks;
                return MC_OK;
            }
            catch (const std::invalid_argument&) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            catch (const nlohmann::json::exception&) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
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
        const mc_string_view field {
            .data = MC_TRACK_FIELD_TITLE,
            .length = sizeof(MC_TRACK_FIELD_TITLE) - 1,
        };
        auto range = mc_track_range MC_TRACK_RANGE_DEFAULT;
        range.limit = 1;
        range.fields = &field;
        range.field_count = 1;

        const auto complete = [](mc_result status, const mc_library_query_result* result, const mc_error*, void* data) {
            auto* page = result ? static_cast<mc_track_page*>(result->payload) : nullptr;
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
        const auto submit = [&](PluginRequests& owner, Outcome& outcome) {
            const mc_library_read_track_list payload { tracks.Get(), range, false };
            const auto query = library::BackendRequest(MC_LIBRARY_OPERATION_READ_TRACK_LIST, payload);
            mc_request_id request = 0;
            const auto status = submitOwned(owner, &hostedLibrary, &query, complete, &outcome, &request);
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
        std::thread firstWorker(submit, std::ref(first), std::ref(cancelled));
        const bool held = server.WaitForHeldReply();
        const bool firstSubmitted = awaitSubmission(cancelled);
        if (!held || !firstSubmitted) {
            stopRequests(first);
            session.Disconnect();
        }
        firstWorker.join();
        if (!held || !firstSubmitted || cancelled.submission != MC_OK) {
            if (held) {
                server.ReleaseHeld(false);
            }
            return failure(__LINE__);
        }
        stopRequests(first);
        {
            std::lock_guard lock(cancelled.mutex);
            if (cancelled.calls != 1 || cancelled.status != MC_ERROR_CANCELLED || cancelled.wrongThread) {
                server.ReleaseHeld(false);
                return failure(__LINE__);
            }
        }

        /* a different host shares this session's one-slot transport. */
        std::thread secondWorker(submit, std::ref(second), std::ref(admitted));
        const bool secondSubmitted = awaitSubmission(admitted);
        if (!secondSubmitted) {
            stopRequests(second);
        }
        secondWorker.join();
        if (!secondSubmitted || admitted.submission != MC_OK || !completed(admitted) ||
            admitted.calls != 1 || admitted.status != MC_OK || admitted.title != "Origin" || admitted.wrongThread)
        {
            stopRequests(second);
            server.ReleaseHeld(false);
            return failure(__LINE__);
        }

        /* a successful read after the late reply proves it did not poison the
        connection or invoke the canceled request a second time. */
        if (!server.ReleaseHeld(false) || !server.WaitForReleasedReply()) {
            return failure(__LINE__);
        }
        std::thread thirdWorker(submit, std::ref(second), std::ref(afterLateReply));
        const bool thirdSubmitted = awaitSubmission(afterLateReply);
        if (!thirdSubmitted) {
            stopRequests(second);
        }
        thirdWorker.join();
        if (!thirdSubmitted || afterLateReply.submission != MC_OK || !completed(afterLateReply) ||
            afterLateReply.calls != 1 || afterLateReply.status != MC_OK ||
            afterLateReply.title != "Origin" || afterLateReply.wrongThread || cancelled.calls != 1)
        {
            stopRequests(second);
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

    int serveTuiPlayer() {
        using Json = nlohmann::json;
        std::atomic<unsigned> removals = 0, mutes = 0;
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

            if (name == "toggle_mute") {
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
            auto overview = playerOverview(disconnected ? 0.55 : 0.35, true, mutes && !disconnected);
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
        return allowReconnect && mutes == 1 && removals == 1 ? 0 : 1;
    }

    /* browsing a second caller-owned session leaves playback on the first server
    until the application explicitly selects remote playback again. */
    bool checkControllerSelection() {
        using namespace musik::core;
        using namespace musik::core::api;
        using Json = nlohmann::json;

        std::atomic<unsigned> firstCommands = 0, secondCommands = 0;
        std::atomic<bool> holdFirstOverview = true;
        Server firstServer(Server::PlaybackScript(
            [player = observingPlayer(0.25, firstCommands), &holdFirstOverview](
                const Json& request, Json reply, const Server::Reply& send, const Server::Reply& hold)
            {
                const bool delay = request.at("name") == "get_playback_overview" && holdFirstOverview.exchange(false);
                player(request, std::move(reply), delay ? hold : send, hold);
            }));
        Server secondServer(observingPlayer(0.75, secondCommands));
        runtime::MessageQueue host;
        Context context(TestHostOptions(host));
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        auto options = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
        options.host = { "127.0.0.1", 9 };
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
        auto secondLibrary = second.OpenLibrary();
        context.SetLibrary(firstLibrary);
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK) {
            return failure(__LINE__);
        }
        auto playback = context.GetPlayback();
        const auto observed = [&](double volume, mc_playback_state state) {
            const auto sample = playback.Snapshot();
            return sample && sample->volume == volume && sample->state == state;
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
                const auto snapshot = playback.Snapshot();
                return snapshot && snapshot->volume == 0.75 && snapshot->position >= 2 && secondCommands == 2;
            }) || firstCommands != 1)
        {
            return failure(__LINE__);
        }

        const int64_t id = 1;
        const std::vector<int64_t> oversized(100001, id);
        if (playback.ReplaceQueue(MakeTrackList(secondLibrary, oversized.data(), oversized.size())) != MC_ERROR_REQUEST_TOO_LARGE) {
            return failure(__LINE__);
        }
        const auto tracks = MakeTrackList(secondLibrary, &id, 1);
        if (playback.HotSwapQueue(tracks, tracks.Size()) != MC_ERROR_NOT_FOUND) {
            return failure(__LINE__);
        }

        /* reconnecting an explicit session creates a new library connectionVersion. */
        context.SetLibrary(firstLibrary);
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_ERROR_STALE_SNAPSHOT ||
            !observed(0.75, MC_PLAYBACK_PLAYING))
        {
            return failure(__LINE__);
        }
        context.SetLibrary(secondLibrary);
        auto renewed = first.OpenLibrary();
        Library local(".");
        if (context.ConfigurePlaybackDestination(local) != MC_ERROR_INVALID_ARGUMENT ||
            mc_context_configure_playback_destination(context.Get(), MC_PLAYBACK_DESTINATION_LOCAL, secondLibrary.Get()) != MC_ERROR_INVALID_ARGUMENT ||
            context.ConfigurePlaybackDestination(firstLibrary) != MC_ERROR_STALE_SNAPSHOT ||
            !observed(0.75, MC_PLAYBACK_PLAYING))
        {
            return failure(__LINE__);
        }
        if (context.ConfigurePlaybackDestination(renewed) != MC_OK ||
            !wait([&] { return observed(0.25, MC_PLAYBACK_PLAYING); }))
        {
            return failure(__LINE__);
        }
        return context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) == MC_OK &&
            wait([&] { return observed(0.75, MC_PLAYBACK_PLAYING); });
    }

    bool checkPlaybackModeTransport() {
        using namespace musik::core;
        using namespace musik::core::api;
        using Json = nlohmann::json;
        constexpr size_t queueLength = 10001;
        std::atomic<unsigned> commands = 0;
        std::atomic<bool> awaitingRecovery = false;
        std::atomic<unsigned> displayReads = 0;
        std::atomic<unsigned> playTracks = 0;
        std::atomic<unsigned> foreignIdPages = 0;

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
                if (options.at("offset") == 999) {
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
        api::Settings settings { MC_SETTINGS_APPLICATION };
        settings.Write({
            Setting(prefs::keys::RemoteLibraryHostname, "127.0.0.1"),
            Setting(prefs::keys::RemoteLibraryWssPort, static_cast<int32_t>(server.Port())),
            Setting(prefs::keys::RemoteLibraryViewed, true)
        });
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_ALL;
        Context context(options);
        auto playback = context.GetPlayback();
        const auto wait = [&](auto ready) {
            return AwaitTestHost(host, [&] { return context.Dispatch() == MC_OK && ready(); });
        };
        if (context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_REMOTE) != MC_OK ||
            !wait([&] { return playback.Status().availability == MC_PLAYBACK_READY; }) ||
            !server.WaitForHeldReply() || playback.Queue() || playback.Snapshot()->state != MC_PLAYBACK_PAUSED ||
            !server.ReleaseHeld(false) || !wait([&] { return playback.Queue().has_value(); }))
        {
            return failure(__LINE__);
        }
        const auto before = playback.Queue();
        /* a malformed update while paused must trigger a fresh read even though
        the queue revision has not changed and the server sends no further events. */
        if (playback.Control(MC_PLAYBACK_SET_POSITION, 8) != MC_OK ||
            !wait([&] { return playback.Status().result == MC_ERROR_IO; }) ||
            playback.Snapshot() || !wait([&] { return !awaitingRecovery.load(); }) || !server.ReleaseHeld(false) ||
            !wait([&] { return playback.Status().availability == MC_PLAYBACK_READY; }))
        {
            std::fputs("paused playback failed to recover from an invalid overview\n", stderr);
            return failure(__LINE__);
        }
        const auto recovered = playback.Snapshot();
        const auto recoveredQueue = playback.Queue();
        if (!recovered || recovered->state != MC_PLAYBACK_PAUSED || recovered->position != 8 ||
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
            commands != 1 || playback.Snapshot()->state != MC_PLAYBACK_PAUSED || !server.ReleaseHeld(false) ||
            !wait([&] { return playback.Snapshot()->state == MC_PLAYBACK_PLAYING; }) ||
            playback.Queue()->Size() != 0 || playback.Remove(*before, 0) != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }
        /* drop the next command after the server received it. the new session
        must rebuild from the server and must never retry that command. */
        if (playback.Control(MC_PLAYBACK_NEXT) != MC_OK || !server.WaitForHeldReply() ||
            !server.ReleaseHeld(true) || !wait([&] { return playback.Status().availability != MC_PLAYBACK_READY; }) ||
            context.ReconnectRemoteLibrary() != MC_OK ||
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
        ReadTracks(context, foreign, { 1000, 1, { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_THUMBNAIL_ID } },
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
        const auto cancelled = ReadTracks(context, foreign, { 999, 1, { MC_TRACK_FIELD_TITLE } },
            [&](mc_result result, TrackPage, std::string_view) { read = result; });
        if (!server.WaitForHeldReply() || context.Cancel(cancelled) != MC_OK ||
            !wait([&] { return read.has_value(); }) || *read != MC_ERROR_CANCELLED || !server.ReleaseHeld(false))
        {
            return failure(__LINE__);
        }
        read.reset();
        ReadTracks(context, foreign, { 999, 1, { MC_TRACK_FIELD_TITLE } },
            [&](mc_result result, TrackPage, std::string_view) { read = result; });
        if (!server.WaitForHeldReply() || context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) != MC_OK ||
            !server.ReleaseHeld(false) || !wait([&] { return read.has_value(); }) || *read != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }
        return true;
    }

    bool checkManagedRemote(const std::string& fixture) {
        using namespace musik::core;
        using namespace musik::core::api;

        Server server(true);
        api::Settings settings { MC_SETTINGS_APPLICATION };
        settings.Write({
            Setting(prefs::keys::RemoteLibraryHostname, "127.0.0.1"),
            Setting(prefs::keys::RemoteLibraryWssPort, static_cast<int32_t>(server.Port())),
            Setting(prefs::keys::RemoteLibraryViewed, true)
        });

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

        if (context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL ||
            context.SelectLibrary(MC_LIBRARY_REMOTE) != MC_OK || !wait(remoteReady))
        {
            return failure(__LINE__);
        }
        OpenTrackSearch(context, {}, [&](mc_result result, TrackList selection, std::string_view) {
            completed = result;
            tracks = std::move(selection);
        });
        if (!wait([&] { return completed.has_value(); }) || completed != MC_OK || tracks.Size() != 2) {
            return failure(__LINE__);
        }

        auto origin = tracks.Ref(0);
        auto playback = context.GetPlayback();
        if (playback.UseTrack(origin, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
            return failure(__LINE__);
        }
        const auto remoteQueue = playback.Queue();
        if (!remoteQueue || remoteQueue->Size() != 1 || context.SelectLibrary(MC_LIBRARY_LOCAL) != MC_OK ||
            context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL ||
            playback.UseTrack(origin, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND ||
            playback.Remove(*remoteQueue, 0) != MC_ERROR_STALE_SNAPSHOT)
        {
            return failure(__LINE__);
        }
        const auto localQueue = playback.Queue();
        if (!localQueue || localQueue->Size() != 0)
        {
            return failure(__LINE__);
        }

        const auto readOrigin = [&] {
            completed.reset();
            ReadTrack(context, origin, { MC_TRACK_FIELD_TITLE },
                [&](mc_result result, TrackPage found, std::string_view) {
                    completed = result;
                    page = std::move(found);
                });
            return wait([&] { return completed.has_value(); });
        };
        if (!readOrigin() || completed != MC_OK || page.Size() != 1 || page.Track(0).Title() != "Origin") {
            return failure(__LINE__);
        }

        /* A new connection to the same address must still invalidate old references. */
        if (context.SelectLibrary(MC_LIBRARY_REMOTE) != MC_OK || context.ReconnectRemoteLibrary() != MC_OK) {
            return failure(__LINE__);
        }
        if (!wait(remoteReady)) {
            return failure(__LINE__);
        }
        if (!readOrigin() || completed != MC_ERROR_IO) {
            std::fprintf(stderr, "Retained remote read completed with %d\n", completed.value_or(MC_ERROR_BUSY));
            return failure(__LINE__);
        }
        if (playback.UseTrack(origin, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND) {
            return failure(__LINE__);
        }

        /* A separately configured connection can own the managed playback queue. */
        Server explicitServer(true);
        auto remoteOptions = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
        remoteOptions.host = { "127.0.0.1", 9 };
        remoteOptions.websocket_port = explicitServer.Port();
        remoteOptions.max_pending_queries = 1;
        /* destroying a session retires its queued initial snapshot. */
        bool destroyedCalled = false;
        {
            RemoteSession retired(remoteOptions);
            if (retired.SetCallback(context, [&](mc_remote_state) { destroyedCalled = true; }) != MC_OK) {
                return failure(__LINE__);
            }
        }
        if (context.Dispatch() != MC_OK || destroyedCalled) {
            return failure(__LINE__);
        }
        /* moving transfers stable callback storage; assignment first retires
        the destination's previously queued observer. */
        bool movedCalled = false;
        bool displacedCalled = false;
        {
            RemoteSession moving(remoteOptions);
            if (moving.SetCallback(context, [&](mc_remote_state) { movedCalled = true; }) != MC_OK) {
                return failure(__LINE__);
            }
            RemoteSession transferred(std::move(moving));
            RemoteSession destination(remoteOptions);
            if (destination.SetCallback(context, [&](mc_remote_state) { displacedCalled = true; }) != MC_OK) {
                return failure(__LINE__);
            }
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
            const mc_library_changed_fn markLibrary = [](void* data, bool) {
                *static_cast<bool*>(data) = true;
            };
            if (context.SetLibraryChangedCallback(markLibrary, &retiredLibraryCalled) != MC_OK ||
                session.SetCallback(context, [&](mc_remote_state) {
                    replaced = context.SetLibraryChangedCallback(replace ? markLibrary : nullptr,
                        replace ? &replacementLibraryCalled : nullptr) == MC_OK;
                }) != MC_OK)
            {
                return failure(__LINE__);
            }
            const auto target = context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL
                ? MC_LIBRARY_REMOTE
                : MC_LIBRARY_LOCAL;
            if (context.SelectLibrary(target) != MC_OK || context.Dispatch() != MC_OK ||
                !replaced || retiredLibraryCalled || replacementLibraryCalled ||
                session.SetCallback(context, {}) != MC_OK)
            {
                std::fprintf(stderr, "reentrant library replacement=%d retired=%d new=%d\n",
                    replaced, retiredLibraryCalled, replacementLibraryCalled);
                return failure(__LINE__);
            }
            /* the replacement starts receiving only fresh notifications. */
            if (replace &&
                (context.SelectLibrary(target == MC_LIBRARY_LOCAL ? MC_LIBRARY_REMOTE : MC_LIBRARY_LOCAL) != MC_OK ||
                    context.Dispatch() != MC_OK || !replacementLibraryCalled))
            {
                return failure(__LINE__);
            }
            if (context.SetLibraryChangedCallback(nullptr) != MC_OK) {
                return failure(__LINE__);
            }
        }
        /* an unselected session must wake the host and deliver on dispatch,
        independently of the context's selected-library notification. */
        std::vector<mc_remote_state> states;
        const auto owner = std::this_thread::get_id();
        bool wrongThread = false;
        if (session.SetCallback(context, [&](mc_remote_state state) {
            wrongThread |= std::this_thread::get_id() != owner;
            states.push_back(state);
        }) != MC_OK || !states.empty() || !wait([&] { return !states.empty(); }) ||
            states.back() != MC_REMOTE_DISCONNECTED)
        {
            return failure(__LINE__);
        }
        /* a foreign thread cannot replace the dispatcher subscription. */
        mc_result foreignStatus = MC_OK;
        bool foreignCalled = false;
        std::thread foreign([&] {
            foreignStatus = session.SetCallback(context, [&](mc_remote_state) { foreignCalled = true; });
        });
        foreign.join();
        if (foreignStatus != MC_ERROR_WRONG_THREAD || foreignCalled) {
            return failure(__LINE__);
        }
        completed.reset();
        session.Connect(context, [&](mc_result result, mc_remote_state, std::string_view) { completed = result; });
        if (!wait([&] { return completed.has_value(); }) || completed != MC_OK) {
            return failure(__LINE__);
        }

        if (!wait([&] { return !states.empty() && states.back() == MC_REMOTE_CONNECTED; }) || wrongThread) {
            return failure(__LINE__);
        }
        /* replacing an observer discards queued delivery to the old callback. */
        bool retiredCalled = false;
        if (session.SetCallback(context, [&](mc_remote_state) { retiredCalled = true; }) != MC_OK ||
            session.SetCallback(context, {}) != MC_OK || context.Dispatch() != MC_OK || retiredCalled)
        {
            return failure(__LINE__);
        }
        /* self-removal is safe even though the C++ wrapper owns the closure. */
        bool removed = false;
        if (session.SetCallback(context, [&](mc_remote_state) {
            removed = session.SetCallback(context, {}) == MC_OK;
        }) != MC_OK || !wait([&] { return removed; })) {
            return failure(__LINE__);
        }
        if (session.SetCallback(context, [&](mc_remote_state state) { states.push_back(state); }) != MC_OK) {
            return failure(__LINE__);
        }

        auto explicitLibrary = session.OpenLibrary();
        if (mc_context_set_library(context.Get(), explicitLibrary.Get()) != MC_OK) {
            return failure(__LINE__);
        }
        completed.reset();
        OpenTrackSearch(context, {}, [&](mc_result result, TrackList selection, std::string_view) {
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
        OpenTrackSearch(context, TrackSearch { { kHeldSearch } }, [&](mc_result result, TrackList, std::string_view) {
            completed = result;
        });
        if (!explicitServer.WaitForHeldReply()) {
            return failure(__LINE__);
        }
        std::optional<mc_result> excessStatus;
        OpenTrackSearch(context, {}, [&](mc_result result, TrackList, std::string_view) { excessStatus = result; });
        if (!wait([&] { return excessStatus.has_value(); }) || excessStatus != MC_ERROR_BUSY || completed ||
            !explicitServer.ReleaseHeld(false) || !wait([&] { return completed.has_value(); }) || completed != MC_OK)
        {
            return failure(__LINE__);
        }
        if (session.Disconnect() != MC_OK ||
            !wait([&] { return context.GetLibraryStatus().state == MC_LIBRARY_DISCONNECTED &&
                states.back() == MC_REMOTE_DISCONNECTED; }))
        {
            return failure(__LINE__);
        }
        if (context.GetLibrary() ||
            mc_context_set_library(context.Get(), explicitLibrary.Get()) != MC_ERROR_NOT_FOUND ||
            playback.UseTrack(tracks.Ref(0), MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_NOT_FOUND ||
            context.SelectLibrary(MC_LIBRARY_LOCAL) != MC_OK ||
            context.GetLibraryStatus().kind != MC_LIBRARY_LOCAL)
        {
            return failure(__LINE__);
        }
        if (!checkLibraryHostReadCancellation(context, host)) {
            return failure(__LINE__);
        }

        /* a caller-owned session can outlive its context without retaining
        host callback state or delivering a queued initial notification. */
        bool afterShutdown = false;
        if (session.SetCallback(context, [&](mc_remote_state) { afterShutdown = true; }) != MC_OK ||
            context.Close() != MC_OK || afterShutdown || session.Disconnect() != MC_OK)
        {
            return failure(__LINE__);
        }
        return !afterShutdown;
    }
}

bool CheckLibraryBackendPlugin();

/* Run parity, managed runtime, or malformed-response scenarios in an isolated runtime. */
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::strcmp(argv[1], "--library-backend-plugin") == 0) {
            return CheckLibraryBackendPlugin() ? 0 : 1;
        }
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
        if (argc > 1 && std::strcmp(argv[1], "--parity") == 0) {
            return argc == 3 && checkBackendParity(argv[2]) ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--backend-search") == 0) {
            return argc == 3 && checkBackendParity(argv[2], true) ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--configured-remotes") == 0) {
            return checkConfiguredRemotes() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--versions") == 0) {
            return checkRemoteVersions() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--playback-mode") == 0) {
            return checkPlaybackModeTransport() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--controller-selection") == 0) {
            return checkControllerSelection() ? 0 : 1;
        }
        if (argc > 1 && std::strcmp(argv[1], "--managed") == 0) {
            return argc == 3 && checkManagedRemote(argv[2]) ? 0 : 1;
        }
        Server server;
        Listener listener;
        WebSocketClient client(nullptr, &listener);
        client.Connect("127.0.0.1", server.Port(), "", false);
        if (!listener.WaitForConnection()) {
            return 1;
        }

        const auto enqueue = [&] {
            return client.EnqueueQuery(std::make_shared<SearchTrackListQuery>(
                SearchTrackListQuery::MatchType::Substring, "", TrackSortType::Album));
        };
        const auto malformed = enqueue();
        if (malformed.empty() || !listener.WaitForFailures(1)) {
            return 1;
        }
        const auto unanswered = enqueue();
        if (unanswered.empty() || !listener.WaitForFailures(2)) {
            return 1;
        }

        client.Disconnect();
        if (!listener.Matches(malformed, unanswered)) {
            return 1;
        }
        if (checkRemoteAbi()) {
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
