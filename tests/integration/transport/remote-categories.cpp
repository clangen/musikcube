#include "ApiHost.h"
#include <musikcore/musikcore.hpp>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/common/version.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/QueryRegistry.h>
#include <musikcore/library/query/SavePlaylistQuery.h>
#include <musikcore/library/query/AlbumListQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#include <musikcore/library/query/CategoryTrackListQuery.h>
#include <musikcore/library/query/GetPlaylistQuery.h>
#include <musikcore/library/query/ListPlaylistsQuery.h>
#include <musikcore/library/query/util/PlaylistOrder.h>
#include <musikcore/db/Connection.h>
#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>
#include <nlohmann/json.hpp>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
    using Json = nlohmann::json;
    using Socket = websocketpp::server<websocketpp::config::asio>;

    bool checkAlbumPages(musik::core::db::Connection& db) {
        using musik::core::library::query::AlbumListQuery;
        const auto base = Json::parse(AlbumListQuery().SerializeQuery());
        const auto run = [&](const Json& options) {
            auto request = base;
            request["options"].update(options);
            const auto query = AlbumListQuery::DeserializeQuery(Json::parse(request.dump()));
            if (!query->Run(db)) {
                throw std::runtime_error("album page query failed");
            }
            auto response = Json::parse(query->SerializeResult());
            auto remote = AlbumListQuery::DeserializeQuery(Json::parse(query->SerializeQuery()));
            remote->DeserializeResult(response.dump());
            if (Json::parse(remote->SerializeResult()) != response) {
                throw std::runtime_error("album page did not round trip");
            }
            return response;
        };

        const auto full = run(Json::object());
        if (full.contains("total") || full.at("result").size() != 3) {
            return false;
        }
        for (int offset = 0; offset < 3; ++offset) {
            const auto page = run({ { "offset", offset }, { "limit", 1 } });
            if (page.at("total") != 3 || page.at("result") != Json::array({ full.at("result").at(offset) })) {
                return false;
            }
        }
        const auto pastEnd = run({ { "offset", 10 }, { "limit", 2 } });
        const auto filtered = run({ { "offset", 1 }, { "limit", 2 }, { "filter", "rTi" } });
        const auto scoped = run({ { "offset", 0 }, { "limit", 2 }, { "scope", { { "sources", { 1 } } } } });
        const auto empty = run({ { "offset", 0 }, { "limit", 2 }, { "scope", { { "sources", Json::array() } } } });
        if (pastEnd.at("total") != 3 || !pastEnd.at("result").empty() ||
            filtered.at("total") != 2 || filtered.at("result").at(0).at("id") != 99 ||
            scoped.at("total") != 1 || scoped.at("result").size() != 1 ||
            empty.at("total") != 0 || !empty.at("result").empty())
        {
            return false;
        }
        for (const Json invalid : { Json{{"offset", 1}}, Json{{"limit", 1}}, Json{{"offset", -1}, {"limit", 1}},
                 Json{{"offset", 0}, {"limit", 0}}, Json{{"offset", 0}, {"limit", 1001}} })
        {
            auto request = base;
            request["options"].update(invalid);
            try {
                AlbumListQuery::DeserializeQuery(Json::parse(request.dump()));
                return false;
            }
            catch (const std::invalid_argument&) {
            }
        }
        return true;
    }

    /* a failed evaluation must never be mistaken for a valid empty source. */
    bool checkPlaylistCopies(const char* root) {
        using namespace musik::core;
        using library::query::SavePlaylistQuery;
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        api::Context owner(options);
        const auto view = api::Library::OpenLocal(owner, root, api::LibraryAccess::ReadWrite);
        auto writer = std::static_pointer_cast<library::LocalLibraryService>(view.Get()->instance->Service());
        auto& db = writer->GetConnection();
        if (db.Execute("INSERT INTO playlists(id) VALUES(1),(2),(3),(4)") != db::Okay ||
            db.Execute(R"(INSERT INTO smart_playlists(playlist_id,definition,revision) VALUES
                (2,'{"version":2}',1),(3,'invalid',1),
                (4,'{"version":1,"where":{"op":"match_all"},"order":"title","max_tracks":0}',1))") != db::Okay)
        {
            return false;
        }
        unsigned changes = 0;
        auto observer = writer->LibraryChanged.Subscribe([&](int, int64_t) { ++changes; });
        const std::pair<int64_t, mc_result> cases[] {
            { 2, MC_ERROR_UNSUPPORTED },
            { 3, MC_ERROR_IO },
            { 4, MC_OK },
        };
        for (const auto& [source, expected] : cases) {
            auto copy = SavePlaylistQuery::Save(writer, "Copy", "playlists", source);
            auto append = SavePlaylistQuery::Append(writer, 1, "playlists", source);
            if (!copy->Run(db) || copy->ResultCode() != expected ||
                !append->Run(db) || append->ResultCode() != expected)
            {
                std::fprintf(stderr, "wrong copy or append outcome for source %d\n", (int) source);
                return false;
            }
            if (expected != MC_OK) {
                auto reply = SavePlaylistQuery::Save(writer, "Copy", "playlists", source);
                reply->DeserializeResult(copy->SerializeResult());
                if (reply->GetStatus() != db::IQuery::Finished || reply->ResultCode() != expected) {
                    std::fputs("lost explicit category refusal in remote response\n", stderr);
                    return false;
                }
            }
            library::query::ListPlaylistsQuery entries;
            const bool saved = expected == MC_OK;
            if (!entries.Run(db) || entries.GetResult().size() != (saved ? 5u : 4u) || changes != (saved ? 2u : 0u)) {
                std::fputs("playlist copy did not commit or roll back atomically\n", stderr);
                return false;
            }
        }
        return true;
    }

    bool checkDuplicateKeys() {
        const auto request = R"({"name":"SmartPlaylistQuery","options":{"operation":3,"scope":{"sources":null},
            "playlist":{"id":0,"name":"Ambiguous","source":null,"revision":0,"definition":{"version":1,
            "where":{"op":"match_all"},"order":"title","max_tracks":1,"max_tracks":0}}}})";
        try {
            musik::core::library::QueryRegistry::CreateLocalQueryFor(request, nullptr);
        }
        catch (const std::invalid_argument&) {
            return true;
        }
        std::fputs("duplicate smart playlist limit accepted\n", stderr);
        return false;
    }

    /* prove the existing wire decoders preserve intersected selections and the
    track text filter; accepting command names alone cannot establish parity. */
    bool checkExistingQuerySemantics() {
        using namespace musik::core;
        namespace query = library::query;
        db::Connection db;
        if (db.Open(":memory:") != db::Okay) {
            return false;
        }
        const char* setup[] {
            "CREATE TABLE tracks(id INTEGER PRIMARY KEY, title TEXT, duration INTEGER, visible INTEGER, "
            "album_id INTEGER, visual_artist_id INTEGER, visual_genre_id INTEGER, disc INTEGER, track INTEGER)",
            "CREATE TABLE albums(id INTEGER PRIMARY KEY, name TEXT)",
            "CREATE TABLE artists(id INTEGER PRIMARY KEY, name TEXT, sort_order INTEGER)",
            "CREATE TABLE genres(id INTEGER PRIMARY KEY, name TEXT, sort_order INTEGER)",
            "CREATE TABLE track_genres(track_id INTEGER, genre_id INTEGER)",
            "ALTER TABLE tracks ADD COLUMN rating INTEGER DEFAULT 0",
            "CREATE TABLE meta_keys(id INTEGER PRIMARY KEY, name TEXT)",
            "CREATE TABLE meta_values(id INTEGER PRIMARY KEY, meta_key_id INTEGER, content TEXT)",
            "CREATE TABLE track_meta(track_id INTEGER, meta_value_id INTEGER)",
            "INSERT INTO meta_keys VALUES(1,'year')", "INSERT INTO meta_values VALUES(5,1,'1995'),(6,1,'2000')",
            "INSERT INTO track_meta VALUES(42,5),(17,5),(20,6)",
            "CREATE VIEW extended_metadata AS SELECT tracks.id, 0 AS source_id, meta_values.id AS meta_value_id, "
            "meta_keys.name AS key, meta_values.content AS value FROM tracks JOIN track_meta ON "
            "tracks.id=track_meta.track_id JOIN meta_values ON meta_values.id=track_meta.meta_value_id JOIN meta_keys "
            "ON meta_keys.id=meta_values.meta_key_id",
            "INSERT INTO albums VALUES(88,'Album'),(99,'Other')",
            "INSERT INTO artists VALUES(77,'Artist',0),(99,'Other',1)",
            "INSERT INTO genres VALUES(1,'Same name',1),(2,'Same name',2),(3,'Unknown',3)",
            "INSERT INTO tracks(id,title,duration,visible,album_id,visual_artist_id,visual_genre_id,disc,track) VALUES"
            "(42,'needle',1,1,88,77,1,0,1),(17,'needle',1,1,88,77,3,0,2),"
            "(20,'different',1,1,88,77,2,0,3),(21,'needle',1,1,88,99,2,0,4),"
            "(22,'needle',1,1,99,77,2,0,5),(23,'needle',1,0,88,77,2,0,6)"
        };
        for (const auto statement : setup) {
            if (db.Execute(statement) != db::Okay) {
                return false;
            }
        }
        /* duplicate tracks retain distinct playlist occurrence IDs on the wire. */
        if (db.Execute("ALTER TABLE tracks ADD COLUMN external_id TEXT") != db::Okay ||
            db.Execute("ALTER TABLE tracks ADD COLUMN source_id INTEGER") != db::Okay ||
            db.Execute("UPDATE tracks SET external_id='same', source_id=1 WHERE id=42") != db::Okay ||
            db.Execute("CREATE TABLE playlist_tracks(id INTEGER PRIMARY KEY, track_external_id TEXT, "
                "source_id INTEGER, playlist_id INTEGER, sort_order INTEGER)") != db::Okay ||
            db.Execute("INSERT INTO playlist_tracks VALUES(101,'same',1,5,0),(102,'same',1,5,1)") != db::Okay)
        {
            return false;
        }
        if (db.Execute("CREATE TABLE playlists(id INTEGER PRIMARY KEY,source_id INTEGER,name TEXT DEFAULT '')") != db::Okay ||
            db.Execute("CREATE TABLE smart_playlists(playlist_id INTEGER PRIMARY KEY,definition TEXT)") != db::Okay)
        {
            return false;
        }
        query::GetPlaylistQuery playlist(5);
        if (!playlist.Run(db) || playlist.GetResult().ids != std::vector<int64_t>{ 42, 42 } ||
            playlist.GetResult().playlistTrackIds != std::vector<int64_t>{ 101, 102 })
        {
            return false;
        }
        query::CategoryTrackListQuery playlistPage("playlists", 5, "", query::TrackSortType::Album);
        playlistPage.SetLimitAndOffset(1, 1);
        if (!playlistPage.Run(db) || playlistPage.GetResult().playlistTrackIds != std::vector<int64_t> { 102 }) {
            std::fprintf(stderr, "playlist category did not return just the second occurrence\n");
            return false;
        }
        query::GetPlaylistQuery received(5);
        received.DeserializeResult(playlist.SerializeResult());
        if (received.GetResult().ids != playlist.GetResult().ids ||
            received.GetResult().playlistTrackIds != playlist.GetResult().playlistTrackIds)
        {
            return false;
        }
        /* a future or broken definition must never open as a successful empty playlist. */
        if (db.Execute("INSERT INTO playlists(id) VALUES(8),(9),(10)") != db::Okay ||
            db.Execute(R"(INSERT INTO smart_playlists VALUES
                (8,'{"version":2}'),
                (9,'invalid'),
                (10,'{"version":1,"where":{"op":"match_all"},"order":"title","max_tracks":1,"max_tracks":0}'))") != db::Okay)
        {
            return false;
        }
        /* listing needs the kind even when the definition cannot be opened. */
        query::ListPlaylistsQuery listing;
        if (!listing.Run(db) || listing.GetResult().size() != 3 ||
            listing.GetResult().front().kind != MC_PLAYLIST_SMART)
        {
            return false;
        }
        for (bool missing : { true, false }) {
            auto response = Json::parse(listing.SerializeResult());
            auto& row = response["result"].back();
            if (missing) {
                row.erase("kind");
            }
            else {
                row["kind"] = 99;
            }
            query::ListPlaylistsQuery remote;
            try {
                remote.DeserializeResult(response.dump());
                return false;
            }
            catch (const std::exception&) {
                if (remote.GetStatus() != db::IQuery::Failed || !remote.GetResult().empty()) {
                    return false;
                }
            }
        }

        for (int64_t id : { 8, 9, 10 }) {
            const auto expected = id == 8 ? MC_ERROR_UNSUPPORTED : MC_ERROR_IO;
            query::CategoryTrackListQuery category("playlists", id, "", query::TrackSortType::Album);
            query::GetPlaylistQuery direct(id);
            if (!category.Run(db) || category.ResultCode() != expected ||
                !direct.Run(db) || direct.ResultCode() != expected)
            {
                std::fprintf(stderr, "playlist definition failure lost for ID %d\n", (int) id);
                return false;
            }
            query::GetPlaylistQuery response(id);
            response.DeserializeResult(direct.SerializeResult());
            if (response.ResultCode() != expected) {
                return false;
            }
        }
        for (const auto& failure : { Json(0.5), Json(4294967296LL), Json(99), Json(-1) }) {
            query::GetPlaylistQuery response(8);
            try {
                const Json result { { "failure", failure }, { "trackList", Json::array() } };
                response.DeserializeResult(Json { { "result", result } }.dump());
                std::fputs("invalid track list failure was accepted\n", stderr);
                return false;
            }
            catch (const std::invalid_argument&) {
                if (response.GetStatus() != db::IQuery::Failed) {
                    return false;
                }
            }
        }
        /* equal keys and repeated tracks are repaired by occurrence, without touching other playlists. */
        if (db.Execute("INSERT INTO playlists(id) VALUES(5),(6)") != db::Okay ||
            db.Execute("UPDATE playlist_tracks SET sort_order=2 WHERE playlist_id=5") != db::Okay ||
            db.Execute("INSERT INTO playlist_tracks VALUES(201,'a',1,6,0),(202,'b',1,6,1),"
                "(203,'same',1,6,2),(301,'same',1,7,2)") != db::Okay ||
            query::CompactPlaylistPositions(db) != db::Okay || db.LastModifiedRowCount() != 2)
        {
            return false;
        }
        {
            db::Statement orders("SELECT sort_order FROM playlist_tracks ORDER BY id", db);
            for (int position : { 0, 1, 0, 1, 2, 2 }) {
                if (orders.Step() != db::Row || orders.ColumnInt32(0) != position) {
                    return false;
                }
            }
            if (orders.Step() != db::Done || query::CompactPlaylistPositions(db) != db::Okay ||
                db.LastModifiedRowCount() != 0)
            {
                return false;
            }
        }
        const query::category::PredicateList selections { { "artist", 77 }, { "album", 88 } };
        query::CategoryTrackListQuery tracks(selections, "needle", query::TrackSortType::Album);
        const auto decoded = query::CategoryTrackListQuery::DeserializeQuery(Json::parse(tracks.SerializeQuery()));
        if (!decoded->Run(db) || decoded->GetResult().ids != std::vector<int64_t> { 42, 17 }) {
            return false;
        }
        query::CategoryListQuery categories(query::CategoryListQuery::MatchType::Substring, "genre", selections);
        auto mismatched = Json::parse(categories.SerializeQuery());
        mismatched["options"]["outputType"] = 3;
        try {
            query::CategoryListQuery::DeserializeQuery(mismatched);
            std::fprintf(stderr, "category decoder accepted a mismatched output type\n");
            return false;
        }
        catch (const std::invalid_argument&) {
        }
        const auto decodedCategories = query::CategoryListQuery::DeserializeQuery(Json::parse(categories.SerializeQuery()));
        if (!decodedCategories->Run(db) || decodedCategories->GetResult()->size() != 3) {
            return false;
        }
        if (db.Execute("ALTER TABLE tracks ADD COLUMN album_artist_id INTEGER") != db::Okay ||
            db.Execute("UPDATE tracks SET album_artist_id=visual_artist_id") != db::Okay)
        {
            return false;
        }
        if (db.Execute("ALTER TABLE albums ADD COLUMN thumbnail_id INTEGER") != db::Okay) {
            return false;
        }
        auto albumRequest = Json::parse(query::AlbumListQuery().SerializeQuery());
        albumRequest["options"]["filter"] = "rTi";
        const auto albums = query::AlbumListQuery::DeserializeQuery(albumRequest);
        if (!albums->Run(db) || albums->GetResult()->size() != 2 ||
            albums->GetResult()->at(0).id != 88 || albums->GetResult()->at(1).id != 99)
        {
            std::fprintf(stderr, "remote album search did not return both albums by Artist\n");
            return false;
        }
        if (!checkAlbumPages(db)) {
            std::fprintf(stderr, "rich album pagination failed\n");
            return false;
        }
        auto androidQuery = nlohmann::json::parse(categories.SerializeQuery());
        androidQuery["options"]["trackField"] = "album_artist";
        androidQuery["options"]["filter"] = "rTi";
        const auto filtered = query::CategoryListQuery::DeserializeQuery(androidQuery);
        if (!filtered->Run(db) || filtered->GetResult()->size() != 1 || filtered->GetResult()->front().id != 77) {
            std::fprintf(stderr, "remote album artist substring did not match Artist\n");
            return false;
        }
        /* a genre stored only in the junction must appear in the browser and return its track. */
        if (db.Execute("INSERT INTO genres VALUES(6,'Drone',6)") != db::Okay ||
            db.Execute("INSERT INTO track_genres VALUES(42,6),(42,6),(17,2)") != db::Okay) {
            return false;
        }
        query::CategoryListQuery genres(query::CategoryListQuery::MatchType::Substring, "genre", selections);
        query::CategoryTrackListQuery byGenre({ { "genre", 1 }, { "genre", 6 } }, "", query::TrackSortType::Album);
        query::CategoryListQuery scopedGenres(query::CategoryListQuery::MatchType::Substring, "genre", "rone");
        scopedGenres.SetScope(query::LibraryQueryScope::ForSources({ 1 }));
        scopedGenres.SetPage(6, 0, 2);
        query::CategoryListQuery scopedAllGenres(query::CategoryListQuery::MatchType::Substring, "genre");
        scopedAllGenres.SetScope(query::LibraryQueryScope::ForSources({ 1 }));
        scopedAllGenres.SetPage(6, 0, 2);
        if (!genres.Run(db) || genres.GetResult()->size() != 4 || genres.GetResult()->back().id != 6 ||
            !byGenre.Run(db) || byGenre.GetResult().ids != std::vector<int64_t> { 42 } ||
            !scopedGenres.Run(db) || scopedGenres.GetTotal() != 1 || scopedGenres.GetAnchorIndex() != 0 ||
            scopedGenres.GetResult()->size() != 1 || scopedGenres.GetResult()->front().id != 6 ||
            !scopedAllGenres.Run(db) || scopedAllGenres.GetTotal() != 2 || scopedAllGenres.GetAnchorIndex() != 1 ||
            scopedAllGenres.GetResult()->size() != 2 || scopedAllGenres.GetResult()->front().id != 1 ||
            db.Execute("DELETE FROM track_genres") != db::Okay) {
            return false;
        }
        if (db.Execute("INSERT INTO genres VALUES(4,'   ',2)") != db::Okay ||
            db.Execute(
                "INSERT INTO tracks(id,title,duration,visible,album_id,visual_artist_id,visual_genre_id,disc,track) "
                "VALUES(24,'needle',1,1,88,77,4,0,7)") != db::Okay)
        {
            return false;
        }
        query::CategoryListQuery page(query::CategoryListQuery::MatchType::Substring, "genre", selections);
        page.SetTrackFilter("needle");
        page.SetPage(4, 0, 1);
        if (!page.Run(db) || page.GetTotal() != 3 || page.GetAnchorIndex() != 1 || page.GetResult()->size() != 1 ||
            page.GetResult()->at(0).id != 1)
        {
            return false;
        }
        page.SetPage(4, 1, 1);
        if (!page.Run(db) || page.GetTotal() != 3 || page.GetAnchorIndex() != 1 || page.GetResult()->size() != 1 ||
            page.GetResult()->at(0).id != 4 || page.GetResult()->at(0).value != "   ")
        {
            return false;
        }
        page.SetPage(99, 10, 1);
        if (!page.Run(db) || page.GetTotal() != 3 || page.GetAnchorIndex() != SIZE_MAX || !page.GetResult()->empty()) {
            return false;
        }
        query::CategoryListQuery numeric(query::CategoryListQuery::MatchType::Substring, "rating", selections);
        numeric.SetTrackFilter("needle");
        numeric.SetPage(0, 0, 10);
        if (!numeric.Run(db) || numeric.GetTotal() != 1 || numeric.GetAnchorIndex() != 0 ||
            numeric.GetResult()->size() != 1 || numeric.GetResult()->at(0).id != 0)
        {
            return false;
        }
        query::CategoryListQuery duration(query::CategoryListQuery::MatchType::Substring, "duration", selections);
        duration.SetTrackFilter("needle");
        duration.SetPage(1, 0, 10);
        if (!duration.Run(db) || duration.GetTotal() != 1 || duration.GetAnchorIndex() != 0 ||
            duration.GetResult()->size() != 1 || duration.GetResult()->at(0).id != 1)
        {
            return false;
        }
        if (db.Execute("INSERT INTO meta_keys VALUES(2,'composer')") != db::Okay ||
            db.Execute("INSERT INTO meta_values VALUES(7,2,'Composer')") != db::Okay ||
            db.Execute("INSERT INTO track_meta VALUES(42,7)") != db::Okay) {
            return false;
        }
        query::CategoryListQuery custom(query::CategoryListQuery::MatchType::Substring, "composer",
            query::category::PredicateList { { "year", 5 } });
        custom.SetPage(-1, 0, 10);
        if (!custom.Run(db) || custom.GetTotal() != 1 || custom.GetResult()->size() != 1 ||
            custom.GetResult()->at(0).id != 7) {
            return false;
        }
        /* values in a field are alternatives; distinct fields intersect. */
        query::category::PredicateList multi {
            { "artist", 77 }, { "artist", 99 }, { "album", 88 },
            { "year", 5 }, { "year", 6 }, { "year", 5 },
        };
        query::CategoryListQuery multiple(query::CategoryListQuery::MatchType::Substring, "genre", multi);
        multiple.SetPage(-1, 0, 10);
        if (!multiple.Run(db) || multiple.GetTotal() != 3) {
            return false;
        }
        query::CategoryListQuery customMulti(query::CategoryListQuery::MatchType::Substring, "composer", multi);
        customMulti.SetPage(-1, 0, 10);
        if (!customMulti.Run(db) || customMulti.GetTotal() != 1 || customMulti.GetResult()->at(0).id != 7) {
            return false;
        }
        for (int64_t i = 1000; i < 2000; ++i) {
            multi.emplace_back("artist", i);
        }
        query::CategoryListQuery large(query::CategoryListQuery::MatchType::Substring, "genre", multi);
        large.SetPage(-1, 0, 10);
        if (!large.Run(db) || large.GetTotal() != 3) {
            return false;
        }
        query::CategoryListQuery years(query::CategoryListQuery::MatchType::Substring, "year", selections);
        years.SetTrackFilter("needle");
        years.SetPage(5, 0, 10);
        if (!years.Run(db) || years.GetTotal() != 1 || years.GetAnchorIndex() != 0 ||
            years.GetResult()->size() != 1 || years.GetResult()->at(0).id != 5) {
            return false;
        }
        if (db.Execute("INSERT INTO genres VALUES(5,'',0)") != db::Okay ||
            db.Execute("INSERT INTO tracks(id,title,duration,visible,album_id,visual_artist_id,visual_genre_id,disc,track) VALUES(25,'needle',1,1,88,77,5,0,8)") != db::Okay) {
            return false;
        }
        page.SetPage(5, 0, 1);
        if (!page.Run(db) || page.GetTotal() != 4 || page.GetAnchorIndex() != 0 ||
            page.GetResult()->size() != 1 || !page.GetResult()->at(0).value.empty()) {
            return false;
        }
        if (db.Execute("DROP VIEW extended_metadata") != db::Okay) {
            return false;
        }
        query::CategoryListQuery invalid(query::CategoryListQuery::MatchType::Substring, "year");
        invalid.SetPage(-1, 0, 10);
        return !invalid.Run(db);
    }

    /* album query results cross the server wire with custom metadata intact. */
    bool checkAlbumWire() {
        using namespace musik::core::library::query;
        const auto original = Json::parse(
            R"({"result":[{"id":42,"value":"Album","type":"album","metadata":{"album_artist":"Artist","visual_album_artist_id":"17","thumbnail_id":"bad","custom_field":"value"}}]})");
        AlbumListQuery query;
        query.DeserializeResult(original.dump());
        const auto rows = query.GetResult();
        if (rows->size() != 1 || rows->front().id != 42 || rows->front().value != "Album" ||
            AlbumText(rows->front(), "custom_field") != "value" ||
            AlbumInteger(rows->front(), "visual_album_artist_id") != 17 ||
            AlbumInteger(rows->front(), "thumbnail_id") != 0)
        {
            return false;
        }
        return Json::parse(query.SerializeResult()) == original;
    }

    /* serve category replies on a real loopback connection. */
    class Server {
    public:
        /* start an isolated listener and worker without relying on a configured server. */
        Server() {
            this->socket.clear_access_channels(websocketpp::log::alevel::all);
            this->socket.init_asio(&this->io);
            this->socket.set_message_handler([this](auto connection, auto message) {
                const Json request = Json::parse(message->get_payload());
                Json reply { { "id", request.at("id") }, { "name", request.at("name") }, { "type", "response" } };
                if (request.at("name") == "authenticate") {
                    reply["options"]["authenticated"] = true;
                    reply["options"]["environment"]["library_uuid"] = "14186f52-4f6a-4851-85cd-4e27aa147ca8";
                    reply["options"]["environment"]["app_version"] =
                        std::to_string(MUSIKCUBE_VERSION_MAJOR) + "." + std::to_string(MUSIKCUBE_VERSION_MINOR) + ".0";
                }
                else if (request.at("name") != "ping") {
                    const auto query = Json::parse(request.at("options").at("raw_query_data").get<std::string>());
                    ++this->commands;
                    std::string raw;
                    {
                        std::lock_guard lock(this->mutex);
                        raw.swap(this->nextReply);
                    }
                    if (!raw.empty()) {
                        reply["options"]["raw_query_data"] = std::move(raw);
                        this->Send(connection, reply);
                        return;
                    }
                    if (query.at("name") == "TrackPageQuery") {
                        const auto& options = query.at("options");
                        this->valid = this->valid && options.at("filter") == "needle" &&
                            options.at("selections").dump() == R"([["artist",77],["album",88]])";
                        Json rows = Json::array();
                        if (options.at("offset") == 0) {
                            rows.push_back({
                                { "id", 42 },
                                { "values", Json::array({ Json::array({ "needle" }) }) },
                                { "replayGain", { { "explicitPresence", true }, { "albumPeak", 1.0f } } },
                            });
                        }
                        Json result { { "projectedPage",
                            { { "fields", options.at("fields") }, { "rows", rows }, { "total", 1 } } } };
                        reply["options"]["raw_query_data"] = result.dump();
                        this->Send(connection, reply);
                        return;
                    }
                    if (query.at("name") != "CategoryPageQuery") {
                        this->valid = false;
                        this->socket.close(connection, websocketpp::close::status::going_away, "unsupported query");
                        return;
                    }
                    const auto& options = query.at("options");
                    this->valid = this->valid && options.at("trackSearch") == "needle" &&
                        options.at("regularPredicateList").dump() == R"([["artist",77],["album",88]])";
                    if (this->failCategory) {
                        reply["options"]["success"] = false;
                    }
                    else {
                        const Json all = Json::parse(
                            R"([{"id":1,"value":"Same name","type":"genre"},{"id":3,"value":"Unknown","type":"genre"}])");
                        Json rows = Json::array();
                        const auto offset = options.at("offset").get<size_t>();
                        const auto limit = options.at("limit").get<size_t>();
                        for (size_t i = offset; i < all.size() && i - offset < limit; ++i) {
                            rows.push_back(all[i]);
                        }
                        const auto anchor = options.at("anchorId").get<int64_t>();
                        Json result { { "result", rows }, { "total", all.size() },
                            { "anchorIndex",
                                anchor == 1       ? 0
                                    : anchor == 3 ? 1
                                                  : -1 } };
                        if (this->malformed) {
                            result["total"] = "invalid";
                        }
                        reply["options"]["raw_query_data"] = result.dump();
                    }
                    std::lock_guard<std::mutex> lock(this->mutex);
                    if (this->hold) {
                        this->hold = false;
                        this->held = [this, connection, reply] {
                            this->Send(connection, reply);
                        };
                        this->changed.notify_all();
                        return;
                    }
                }
                this->Send(connection, reply);
            });
            this->socket.listen(asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), 0));
            asio::error_code error;
            this->port = this->socket.get_local_endpoint(error).port();
            if (error) {
                throw std::runtime_error(error.message());
            }
            this->socket.start_accept();
            this->worker = std::thread([this] {
                this->socket.run();
            });
        }

        /* join the socket worker before destroying held replies or listener state. */
        ~Server() {
            this->socket.stop();
            this->worker.join();
        }

        /* expose the assigned loopback port without reserving a fixed system port. */
        unsigned short Port() const { return this->port; }

        /* preserve repeated keys and numeric types through the real socket. */
        void ReplyWith(std::string raw) {
            std::lock_guard lock(this->mutex);
            this->nextReply = std::move(raw);
        }

        /* hold the next category reply to establish a cancellation or reconnect race. */
        void Hold() {
            std::lock_guard<std::mutex> lock(this->mutex);
            this->hold = true;
        }

        /* bound the wait for the reply gate so a missing query fails deterministically. */
        bool WaitHeld() {
            std::unique_lock<std::mutex> lock(this->mutex);
            return this->changed.wait_for(lock, std::chrono::seconds(5), [this] {
                return bool(this->held);
            });
        }

        /* resume the gated reply on the socket thread after the test changes request state. */
        void Release() {
            std::function<void()> send;
            {
                std::lock_guard<std::mutex> lock(this->mutex);
                send = std::move(this->held);
            }
            asio::post(this->io, std::move(send));
        }

        std::atomic<unsigned> commands { 0 };
        std::atomic<bool> valid { true };
        std::atomic<bool> failCategory { false };
        std::atomic<bool> malformed { false };

    private:
        /* send through the real socket; a deliberately retired connection may reject the reply. */
        void Send(websocketpp::connection_hdl connection, const Json& reply) {
            websocketpp::lib::error_code error;
            this->socket.send(connection, reply.dump(), websocketpp::frame::opcode::text, error);
        }

        asio::io_context io;
        Socket socket;
        unsigned short port = 0;
        std::thread worker;
        std::mutex mutex;
        std::string nextReply;
        std::condition_variable changed;
        bool hold = false;
        std::function<void()> held;
    };

    /* retain callback data after its borrowed category entries expire. */
    struct Result {
        unsigned calls = 0;
        mc_result status = MC_ERROR_BUSY;
        std::vector<int64_t> ids;
    };

    template<typename Wait>
    bool checkPlaylistReplies(Server& server, musik::core::api::Context& context,
        const musik::core::api::Library& library, const Wait& wait)
    {
        using namespace musik::core::api;
        TrackPredicateQuery rules;
        rules.predicate = Predicate::MatchAll();
        bool outcomes = true;
        const auto checkWrite = [&](std::string raw, mc_result expected, auto submitWrite) {
            server.ReplyWith(raw);
            std::optional<mc_result> result;
            int64_t saved = 0;
            submitWrite([&](mc_result status, int64_t id, std::string_view) {
                result = status;
                saved = id;
            });
            if (!wait([&] {
                    return result.has_value();
                }))
            {
                std::abort();
            }
            if (result != expected || saved != (expected == MC_OK ? 5 : 0)) {
                std::fprintf(stderr, "unexpected result for write reply %s: %d\n", raw.c_str(), (int) *result);
                outcomes = false;
            }
        };

        const auto createSmart = [&](PlaylistWriteCompletion done) {
            auto create = mc_playlist_create_options MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
            create.name = "Smart";
            library.CreateSmartPlaylist(context, create, rules, std::move(done));
        };
        for (const std::string invalid : { "0.5", "4294967296", "99", R"(3,"status":0)" }) {
            checkWrite(R"({"result":{"status":)" + invalid + R"(,"id":5}})", MC_ERROR_OUTCOME_UNKNOWN, createSmart);
        }

        const auto move = [&](PlaylistWriteCompletion done) {
            library.MovePlaylistRows(context, 5, { 0 }, 2, std::move(done));
        };
        const auto remove = [&](PlaylistWriteCompletion done) {
            library.RemovePlaylistRows(context, 5, { 0 }, std::move(done));
        };
        for (const auto* reply : { R"({"result":0.5})", R"({"result":4294967296})", R"({"result":3,"result":0})" }) {
            checkWrite(reply, MC_ERROR_OUTCOME_UNKNOWN, move);
            checkWrite(reply, MC_ERROR_OUTCOME_UNKNOWN, remove);
        }
        for (const auto expected : { MC_OK, MC_ERROR_UNSUPPORTED, MC_ERROR_NOT_FOUND, MC_ERROR_INVALID_ARGUMENT }) {
            const auto reply = Json { { "result", expected } }.dump();
            checkWrite(reply, expected, move);
            checkWrite(reply, expected, remove);
        }

        const auto checkRead = [&](const char* raw, auto submitRead) {
            server.ReplyWith(raw);
            std::optional<mc_result> result;
            bool empty = false;
            submitRead([&](mc_result status, auto rows, std::string_view) {
                result = status;
                if constexpr (std::is_same_v<decltype(rows), TrackList>) {
                    empty = !rows;
                }
                else {
                    empty = rows.empty();
                }
            });
            if (!wait([&] {
                    return result.has_value();
                }))
            {
                std::abort();
            }
            if (result != MC_ERROR_IO || !empty) {
                std::fprintf(stderr, "malformed read reply %s reported as %d\n", raw, (int) *result);
                outcomes = false;
            }
        };
        checkRead(R"({"result":[{"id":5,"kind":1,"kind":0,"source_id":null,"name":"Smart"}]})",
            [&](PlaylistListCompletion done) {
                library.ListPlaylists(context, std::move(done));
            });
        for (const auto* reply :
            { R"({"result":{"trackList":[2.5,4]}})", R"({"result":{"trackList":[42],"playlistTrackIds":[7.5]}})",
                R"({"result":{"trackList":[42],"playlistTrackIds":[0]}})",
                R"({"result":{"trackList":[42],"trackList":[17]}})" })
        {
            checkRead(reply, [&](TrackSearchCompletion done) {
                library.OpenPlaylist(context, 5, std::move(done));
            });
        }
        for (const auto* reply : { R"({"result":{"status":0,"tracks":{"trackList":[3.8]}}})",
                 R"({"result":{"status":0,"tracks":{"trackList":[42],"playlistTrackIds":[7]}}})" })
        {
            checkRead(reply, [&](TrackSearchCompletion done) {
                library.OpenTrackPredicateQuery(context, nullptr, rules, std::move(done));
            });
        }
        return outcomes;
    }
}

/* exercise category queries, cancellation, failure and reconnects through the public API. */
int main(int argc, char** argv) {
    using namespace musik::core;
    using namespace musik::core::api;
    const bool copies = argc == 2 && checkPlaylistCopies(argv[1]);
    const bool uniqueKeys = checkDuplicateKeys();
    if (!checkAlbumWire()) {
        std::fprintf(stderr, "album wire metadata did not round trip\n");
        return 1;
    }
    if (!checkExistingQuerySemantics()) {
        std::fprintf(stderr, "existing category wire semantics did not preserve text and both selections\n");
        return 1;
    }
    Server server;
    runtime::MessageQueue host;
    Context context(TestHostOptions(host));
    auto options = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
    options.host = "127.0.0.1";
    options.websocket_port = server.Port();
    options.max_pending_queries = 1;
    RemoteSession session(options);
    std::optional<mc_result> connected;
    /* pump owner-thread completions while the bounded host wait drives socket progress. */
    const auto wait = [&](auto ready) {
        return AwaitTestHost(host, [&] {
            return context.Dispatch() == MC_OK && ready();
        });
    };
    session.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) {
        connected = status;
    });
    if (!wait([&] {
            return connected.has_value();
        }) ||
        connected != MC_OK)
    {
        return 1;
    }
    auto library = session.OpenLibrary();
    /* Submit the same constrained category query in each server state. */
    const auto submit = [&](Result& result, bool search, std::string_view text = "needle") {
        RelatedCategoriesQuery query;
        query.field = "genre";
        query.filter.trackFilter = search ? text : std::string_view {};
        query.filter.selections = { { "artist", 77 }, { "album", 88 } };
        return library.GetRelatedCategories(context, query, [&result](mc_result status, CategoryPage page, std::string_view) {
                ++result.calls;
                result.status = status;
                for (const auto& entry : page.entries) {
                    result.ids.push_back(entry.key);
                }
            });
    };
    /* a server without a capability flag must receive exactly one native query. */
    std::vector<CategoryEntry> retained;
    std::optional<mc_result> status;
    const auto receive = [&](mc_result result, CategoryPage page, std::string_view) {
        status = result;
        retained = std::move(page.entries);
    };
    try {
        RelatedCategoriesQuery invalid;
        invalid.field = "genre";
        invalid.filter.selections = { { "album", -1 } };
        library.GetRelatedCategories(context, invalid, receive);
        return 1;
    }
    catch (const Error& error) {
        if (error.Result() != MC_ERROR_INVALID_ARGUMENT || status) {
            return 1;
        }
    }
    RelatedCategoriesQuery initial;
    initial.field = "genre";
    initial.filter.trackFilter = "needle";
    initial.filter.selections = { { "artist", 77 }, { "album", 88 } };
    library.GetRelatedCategories(context, initial, receive);
    if (!wait([&] {
            return status.has_value();
        }) ||
        status != MC_OK || retained.size() != 2 || retained[0].key != 1 || retained[0].value != "Same name" ||
        retained[1].key != 3 || retained[1].value != "Unknown" || !server.valid || server.commands != 1)
    {
        std::fprintf(stderr, "category values or request routing did not match\n");
        return 1;
    }
    server.failCategory = true;
    Result failed;
    submit(failed, true);
    if (!wait([&] {
            return failed.calls == 1;
        }) ||
        failed.status != MC_ERROR_IO || server.commands != 2)
    {
        return 1;
    }
    server.failCategory = false;
    server.Hold();
    Result canceled;
    const auto id = submit(canceled, true);
    if (!server.WaitHeld() || mc_request_cancel(context.Get(), id) != MC_OK || !wait([&] {
            return canceled.calls == 1;
        }) ||
        canceled.status != MC_ERROR_CANCELLED)
    {
        return 1;
    }
    server.Release();
    if (session.Disconnect() != MC_OK) {
        return 1;
    }
    connected.reset();
    session.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) {
        connected = status;
    });
    if (!wait([&] {
            return connected.has_value();
        }) ||
        connected != MC_OK)
    {
        return 1;
    }
    library = session.OpenLibrary();
    /* retire an in-flight request with its connection before reconnecting. */
    server.Hold();
    Result disconnected;
    submit(disconnected, true);
    if (!server.WaitHeld() || session.Disconnect() != MC_OK || !wait([&] {
            return disconnected.calls == 1;
        }) ||
        disconnected.status != MC_ERROR_IO)
    {
        return 1;
    }
    connected.reset();
    session.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) {
        connected = status;
    });
    if (!wait([&] {
            return connected.has_value();
        }) ||
        connected != MC_OK)
    {
        return 1;
    }
    library = session.OpenLibrary();
    server.Release();
    Result reconnected;
    submit(reconnected, true);
    if (!wait([&] {
            return reconnected.calls == 1;
        }) ||
        reconnected.status != MC_OK || reconnected.ids != std::vector<int64_t> { 1, 3 } || canceled.calls != 1 ||
        disconnected.calls != 1 || server.commands != 5 || !server.valid)
    {
        return 1;
    }
    std::optional<mc_result> pageStatus;
    std::vector<CategoryEntry> page;
    size_t total = 0, anchorIndex = SIZE_MAX;
    const auto pageReceived = [&](mc_result result, CategoryPage resultPage, std::string_view) {
        pageStatus = result;
        page = std::move(resultPage.entries);
        total = resultPage.total;
        anchorIndex = resultPage.anchorIndex.value_or(SIZE_MAX);
    };
    RelatedCategoriesQuery pageQuery;
    pageQuery.field = "genre";
    pageQuery.filter.trackFilter = "needle";
    pageQuery.filter.selections = { { "artist", 77 }, { "album", 88 } };
    pageQuery.anchorKey = 3;
    pageQuery.offset = 1;
    pageQuery.limit = 1;
    library.GetRelatedCategories(context, pageQuery, pageReceived);
    if (!wait([&] {
            return pageStatus.has_value();
        }) ||
        pageStatus != MC_OK || total != 2 || anchorIndex != 1 || page.size() != 1 || page[0].key != 3 ||
        page[0].value != "Unknown")
    {
        return 1;
    }
    pageStatus.reset();
    pageQuery.anchorKey = 99;
    pageQuery.offset = 20;
    library.GetRelatedCategories(context, pageQuery, pageReceived);
    if (!wait([&] {
            return pageStatus.has_value();
        }) ||
        pageStatus != MC_OK || total != 2 || anchorIndex != SIZE_MAX || !page.empty())
    {
        return 1;
    }
    server.malformed = true;
    Result malformed;
    submit(malformed, true);
    if (!wait([&] {
            return malformed.calls == 1;
        }) ||
        malformed.status != MC_ERROR_IO)
    {
        return 1;
    }
    server.malformed = false;
    Result recovered;
    submit(recovered, true);
    if (!wait([&] {
            return recovered.calls == 1;
        }) ||
        recovered.status != MC_OK || malformed.calls != 1)
    {
        return 1;
    }
    TrackQuery trackQuery;
    trackQuery.filter.trackFilter = "needle";
    trackQuery.filter.selections = { { "artist", 77 }, { "album", 88 } };
    trackQuery.fields = { MC_TRACK_FIELD_TITLE };
    trackQuery.limit = 1;
    std::optional<mc_result> trackStatus;
    TrackPage trackPage;
    library.QueryTracks(context, trackQuery, [&](mc_result status, TrackPage page, std::string_view) {
        trackStatus = status;
        trackPage = std::move(page);
    });
    if (!wait([&] {
            return trackStatus.has_value();
        }) ||
        trackStatus != MC_OK || trackPage.Total() != 1 || trackPage.Size() != 1 || trackPage.Id(0) != 42 ||
        trackPage.Track(0).Title() != "needle" || !trackPage.Track(0).ReplayGain() ||
        !trackPage.Track(0).ReplayGain()->album_peak.present || trackPage.Track(0).ReplayGain()->album_peak.value != 1.0f ||
        trackPage.Track(0).ReplayGain()->album_gain.present || !server.valid)
    {
        return 1;
    }
    trackStatus.reset();
    trackQuery.offset = 10;
    library.QueryTracks(context, trackQuery, [&](mc_result status, TrackPage page, std::string_view) {
        trackStatus = status;
        trackPage = std::move(page);
    });
    if (!wait([&] {
            return trackStatus.has_value();
        }) ||
        trackStatus != MC_OK || trackPage.Total() != 1 || trackPage.Size())
    {
        return 1;
    }
    const bool outcomes = checkPlaylistReplies(server, context, library, wait);
    return context.Shutdown() == MC_OK && copies && uniqueKeys && outcomes ? 0 : 1;
}
