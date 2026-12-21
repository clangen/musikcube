#include "../../support/check.h"
#include <musikcore/db/Connection.h>
#include <musikcore/db/SqliteExtensions.h>
#include <musikcore/db/ScopedQueryCancellation.h>
#include <musikcore/library.h>
#include <musikcore/library/query/TrackReadQueries.h>
#include <musikcore/library/query/TrackPredicateQuery.h>

#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string_view>

namespace {
    using namespace musik::core::library::query;

    enum TrackId { firstTrack = 30, secondTrack = 12, thirdTrack = 50, hiddenTrack = 4, missingTrack = 100 };

    constexpr auto fixture =
        "CREATE TABLE albums (id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE artists (id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE genres (id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE replay_gain(track_id INTEGER PRIMARY KEY, track_gain REAL DEFAULT 1.0, track_peak REAL DEFAULT 1.0, album_gain REAL DEFAULT 1.0, album_peak REAL DEFAULT 1.0);"
        "INSERT INTO replay_gain(track_id,track_gain) VALUES(30,-3.25);"
        "CREATE TABLE tracks (id INTEGER PRIMARY KEY, title TEXT, visible INTEGER, duration INTEGER,"
        " album_id INTEGER, visual_artist_id INTEGER, visual_genre_id INTEGER, disc INTEGER, track INTEGER, source_id INTEGER);"
        "CREATE TABLE meta_keys (id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE meta_values (id INTEGER PRIMARY KEY, meta_key_id INTEGER, sort_order INTEGER, content TEXT);"
        "CREATE TABLE track_meta (track_id INTEGER, meta_value_id INTEGER);"
        "INSERT INTO albums VALUES (1,'Blue'),(2,'Green');"
        "INSERT INTO artists VALUES (1,'Fixture Artist');"
        "INSERT INTO genres VALUES (1,'Ambient'),(2,'Drone');"
        "CREATE TABLE track_genres(track_id INTEGER, genre_id INTEGER);"
        "INSERT INTO track_genres VALUES (30,2),(4,2);"
        "INSERT INTO tracks VALUES (30,'Ocean',1,7,1,1,1,1,1,0),(12,'Harbor',1,3,1,1,1,1,2,7),"
        "(50,'Forest',1,11,2,1,1,1,1,7),(4,'Hidden',0,4,2,1,1,1,2,7);"
        "INSERT INTO meta_keys VALUES (1,'composer'),(2,'empty');"
        "INSERT INTO meta_values VALUES (1,1,20,'Second'),(2,1,10,'First'),(3,2,1,'');"
        "INSERT INTO track_meta VALUES (30,1),(30,2),(30,3);";

    /* Verify typed SQL search ordering, album boundaries, pagination, and bound injection-like filter text. */
    bool checkSearch(sqlite3 *database) {
        std::shared_ptr<const TrackListData> rows;
        TrackSearchQuery genre("", TrackMatchMode::Substring, TrackSortType::Title);
        genre.selections = {{ "genre", 2 }};
        if (!genre.Run(database, rows) || rows->ids != std::vector<int64_t> { firstTrack }) {
            return false;
        }
        const TrackSearchQuery artist("  fixture artist  ", TrackMatchMode::Substring, TrackSortType::Album);
        if (!artist.Run(database, rows) ||
            rows->ids != std::vector<int64_t>{ firstTrack, secondTrack, thirdTrack } ||
            rows->albumStarts != std::vector<bool>{ true, false, true } ||
            rows->albumDurations != std::map<size_t, uint64_t>{ { 0, 10 }, { 2, 11 } }) return false;

        /* Regex title sort has no album boundaries. Empty-search pagination still binds the range. */
        const TrackSearchQuery regex("Ocean|Forest", TrackMatchMode::Regex, TrackSortType::Title);
        if (!regex.Run(database, rows) || rows->ids != std::vector<int64_t>{ thirdTrack, firstTrack } ||
            !rows->albumStarts.empty() || !rows->albumDurations.empty()) return false;

        const TrackSearchQuery window("", TrackMatchMode::Substring, TrackSortType::Album, 1, 1);
        if (!window.Run(database, rows) || rows->ids != std::vector<int64_t>{ secondTrack } ||
            rows->albumDurations != std::map<size_t, uint64_t>{ { 0, 3 } }) return false;

        return TrackSearchQuery("' OR 1=1 --", TrackMatchMode::Substring, TrackSortType::Album).Run(database, rows) &&
            rows->ids.empty();
    }

    bool checkSourceSearch(sqlite3* database) {
        std::shared_ptr<const TrackListData> rows;
        TrackSearchQuery query("", TrackMatchMode::Substring, TrackSortType::Album);
        query.scope = LibraryQueryScope::ForSources({ 0 });
        if (!query.Run(database, rows) || rows->ids != std::vector<int64_t> { firstTrack } ||
            rows->albumDurations != std::map<size_t, uint64_t> { { 0, 7 } })
        {
            return false;
        }

        /* replacing a selection value cannot change the query's copied scope. */
        std::vector<int32_t> selected { 7, 0, 7 };
        auto currentScope = LibraryQueryScope::ForSources(selected);
        query.scope = currentScope;
        selected.clear();
        currentScope = LibraryQueryScope::ForSources({});
        if (query.scope.IsUnrestricted() || *query.scope.SourceIds() != std::vector<int32_t> { 0, 7 } ||
            !query.Run(database, rows) || rows->ids != std::vector<int64_t> { firstTrack, secondTrack, thirdTrack })
        {
            return false;
        }

        bool rejected = false;
        try {
            query.scope = LibraryQueryScope::ForSources({ -1 });
        }
        catch (const std::invalid_argument&) {
            rejected = true;
        }
        if (!rejected || !query.Run(database, rows) || rows->ids.size() != 3) {
            return false;
        }

        query.scope = LibraryQueryScope::ForSources({ 7, 7 });
        if (!query.Run(database, rows) || rows->ids != std::vector<int64_t> { secondTrack, thirdTrack } ||
            rows->albumStarts != std::vector<bool> { true, true } ||
            rows->albumDurations != std::map<size_t, uint64_t> { { 0, 3 }, { 1, 11 } })
        {
            return false;
        }

        /* filtering must happen before offset, not after taking a library page. */
        query.limit = 1;
        query.offset = 1;
        if (!query.Run(database, rows) || rows->ids != std::vector<int64_t> { thirdTrack }) {
            return false;
        }

        query.scope = LibraryQueryScope::ForSources({});
        if (!query.Run(database, rows) || !rows->ids.empty() || !rows->albumDurations.empty()) {
            return false;
        }

        query.scope = LibraryQueryScope::ForSources({ 0, 7 });
        query.limit = -1;
        query.offset = 0;
        query.filter = "Harbor";
        if (!query.Run(database, rows) || rows->ids != std::vector<int64_t> { secondTrack }) {
            return false;
        }

        query.scope = LibraryQueryScope::ForSources({ 99 });
        if (!query.Run(database, rows) || !rows->ids.empty()) {
            return false;
        }

        query.scope = LibraryQueryScope {};
        query.filter.clear();
        return query.scope.IsUnrestricted() && query.Run(database, rows) &&
            rows->ids == std::vector<int64_t> { firstTrack, secondTrack, thirdTrack };
    }

    bool checkAlbumIdentity(sqlite3* database) {
        constexpr auto albums =
            "INSERT INTO albums VALUES (3,'Blue'),(4,NULL),(5,NULL);"
            "INSERT INTO tracks VALUES (70,'Other ocean',1,5,3,1,1,1,1,7),"
            "(71,'Other harbor',1,6,3,1,1,1,2,7),"
            "(80,'Untitled first',1,2,4,1,1,1,1,0),"
            "(81,'Untitled second',1,3,5,1,1,1,1,0);";
        if (sqlite3_exec(database, albums, nullptr, nullptr, nullptr) != SQLITE_OK) {
            return false;
        }
        std::shared_ptr<const TrackListData> rows;
        if (!TrackSearchQuery("Blue", TrackMatchMode::Substring, TrackSortType::Album).Run(database, rows) ||
            rows->ids != std::vector<int64_t> { firstTrack, secondTrack, 70, 71 } ||
            rows->albumStarts != std::vector<bool> { true, false, true, false } ||
            rows->albumDurations != std::map<size_t, uint64_t> { { 0, 10 }, { 2, 11 } })
        {
            return false;
        }
        return TrackSearchQuery("Untitled", TrackMatchMode::Substring, TrackSortType::Album).Run(database, rows) &&
            rows->ids == std::vector<int64_t> { 80, 81 } && rows->albumStarts == std::vector<bool> { true, true } &&
            rows->albumDurations == std::map<size_t, uint64_t> { { 0, 2 }, { 1, 3 } };
    }

    bool checkPredicateQuerySchema(musik::core::db::Connection& db) {
        nlohmann::json schema;
        std::vector<mc_predicate_field> fields;
        std::vector<mc_predicate_test> tests;
        std::vector<mc_track_search_order> orders;
        mc_track_predicate_query_schema view {};
        if (!TEST_CHECK(DescribePredicateQuery(db, {}, schema) == MC_OK) ||
            !TEST_CHECK(DecodeSchema(schema, fields, tests, orders, view) == MC_OK) ||
            !TEST_CHECK(!fields.empty() && !tests.empty() && !orders.empty()))
        {
            return false;
        }
        mc_predicate_node leaf {};
        mc_track_predicate_query query = MC_TRACK_PREDICATE_QUERY_DEFAULT;
        query.predicate = {
            .nodes = &leaf,
            .node_count = 1,
        };
        nlohmann::json document;
        std::vector<mc_predicate_node> decoded;
        mc_track_predicate_query readback;
        const auto accepts = [&](int64_t value) {
            leaf.number = value;
            return EncodePredicateQuery(query, document) == MC_OK &&
                DecodePredicateQuery(document, decoded, readback) == MC_OK && decoded.size() == 1 &&
                decoded.front().number == value && decoded.front().op == leaf.op;
        };
        for (const auto& test : tests) {
            const auto field = std::find_if(fields.begin(), fields.end(), [&](const auto& field) {
                return field.type == test.type;
            });
            if (!TEST_CHECK(field != fields.end())) {
                return false;
            }
            leaf.op = test.op;
            leaf.field = field->key;
            leaf.text = test.operand == MC_OPERAND_TEXT ? "abc" : nullptr;
            if (!TEST_CHECK(accepts(test.minimum)) || !TEST_CHECK(accepts(test.maximum)) ||
                (test.minimum != INT64_MIN && !TEST_CHECK(!accepts(test.minimum - 1))) ||
                (test.maximum != INT64_MAX && !TEST_CHECK(!accepts(test.maximum + 1))))
            {
                return false;
            }
        }

        leaf.op = MC_PRED_EQ;
        leaf.field = "tag:unseen";
        constexpr size_t maxOperandBytes = 8 * 1024;
        std::string text(maxOperandBytes, 'x');
        leaf.text = text.c_str();
        if (!TEST_CHECK(accepts(0))) {
            return false;
        }

        /* exercise the largest case-folded GLOB against actual rows. */
        auto search = document;
        search["where"] = { { "field", "title" }, { "op", "contains" }, { "text", text } };
        std::shared_ptr<const TrackListData> matches;
        if (!TEST_CHECK(EvaluatePredicateQuery(db, search, {}, -1, 0, matches) == MC_OK && matches->ids.empty())) {
            return false;
        }

        const auto rejects = [&](const nlohmann::json& predicate) {
            auto oversized = document;
            oversized["where"] = predicate;
            return DecodePredicateQuery(oversized, decoded, readback) == MC_ERROR_REQUEST_TOO_LARGE;
        };

        /* each copy spends its share on both the field key and its value.
        a single extra byte exceeds the total while each value still fits. */
        constexpr size_t totalBytes = 256 * 1024;
        auto operand = document.at("where");
        const auto value = text.substr(0, maxOperandBytes - std::string_view(leaf.field).size());
        operand["text"] = value;
        std::vector<nlohmann::json> group(totalBytes / maxOperandBytes, operand);
        auto full = document;
        full["where"] = { { "any", group } };
        if (!TEST_CHECK(DecodePredicateQuery(full, decoded, readback) == MC_OK)) {
            return false;
        }
        group.back()["text"] = value + "x";
        if (!TEST_CHECK(rejects({ { "any", group } }))) {
            return false;
        }

        const nlohmann::json matchAll { { "op", "match_all" } };
        auto deep = matchAll;
        for (int i = 0; i < 16; ++i) {
            deep = { { "not", deep } };
        }
        if (!TEST_CHECK(rejects(deep)) ||
            !TEST_CHECK(rejects({ { "all", std::vector<nlohmann::json>(256, matchAll) } })))
        {
            return false;
        }

        text += 'x';
        leaf.text = text.c_str();
        if (!TEST_CHECK(EncodePredicateQuery(query, document) == MC_ERROR_REQUEST_TOO_LARGE)) {
            return false;
        }
        leaf.text = "\xff";
        if (!TEST_CHECK(EncodePredicateQuery(query, document) == MC_ERROR_INVALID_ARGUMENT)) {
            return false;
        }
        leaf.field = "tag:";
        leaf.text = "x";
        if (!TEST_CHECK(EncodePredicateQuery(query, document) == MC_ERROR_INVALID_ARGUMENT)) {
            return false;
        }

        /* narrowing the remote schema must preserve its supported subset. */
        schema["orders"] = { "title", "future_order" };
        for (auto& row : schema["tests"]) {
            if (row.at("type") == MC_PRED_FIELD_RATING) {
                row["minimum"] = 1;
                row["maximum"] = 10;
            }
        }
        if (!TEST_CHECK(DecodeSchema(schema, fields, tests, orders, view) == MC_OK) ||
            !TEST_CHECK(orders.size() == 1 && orders.front() == MC_TRACK_SEARCH_TITLE))
        {
            return false;
        }
        return TEST_CHECK(std::any_of(tests.begin(), tests.end(), [](const auto& test) {
            return test.type == MC_PRED_FIELD_RATING && test.minimum == 1 && test.maximum == 5;
        }));
    }

    bool checkPredicateQueries() {
        musik::core::db::Connection db;
        constexpr int64_t now = 1711929601; /* 2024-04-01 00:00:01 UTC */
        constexpr auto tracks =
            "DELETE FROM tracks;"
            "ALTER TABLE tracks ADD COLUMN last_played REAL;"
            "ALTER TABLE tracks ADD COLUMN date_added REAL;"
            "ALTER TABLE tracks ADD COLUMN rating INTEGER;"
            "INSERT INTO genres VALUES(3,'Rock'),(4,'Alternative'),(5,'Rock, Alternative');"
            "INSERT INTO track_genres VALUES(101,3),(101,4),(103,1),(103,4);"
            "INSERT INTO artists VALUES(2,'Guest'),(3,'Fixture Artist, Guest');"
            "CREATE TABLE track_artists(track_id INTEGER, artist_id INTEGER);"
            "INSERT INTO track_artists VALUES(101,1),(101,2);"
            "INSERT INTO tracks(id,source_id,visible,visual_genre_id,rating,last_played,title) VALUES"
            "(101,0,1,5,4,NULL,'A%_?[*]'),"
            "(102,0,1,3,5,julianday('2024-01-02 00:00:01'),'B'),"
            "(103,0,1,1,5,julianday('2024-01-01 00:00:01'),'C'),"
            "(104,7,1,3,4,julianday('2023-12-23 00:00:01'),'D'),"
            "(105,7,1,4,3,NULL,'E'),(106,0,0,3,5,NULL,'F'),"
            "(107,0,1,3,5,julianday('2024-04-01 00:00:02'),'G');"
            "UPDATE tracks SET visual_artist_id=3 WHERE id=101;"
            "UPDATE tracks SET date_added=julianday('2024-01-02 00:00:01') WHERE id<>103;"
            "UPDATE tracks SET date_added=julianday('2024-01-02 00:00:00') WHERE id=103;";
        if (db.Open(":memory:") != musik::core::db::Okay ||
            sqlite3_exec(db.NativeHandle(), fixture, nullptr, nullptr, nullptr) != SQLITE_OK ||
            sqlite3_exec(db.NativeHandle(), tracks, nullptr, nullptr, nullptr) != SQLITE_OK)
        {
            return false;
        }
        if (!TEST_CHECK(checkPredicateQuerySchema(db))) {
            return false;
        }
        auto definition = nlohmann::json::parse(R"({
            "version": 1, "order": "last_played_asc", "max_tracks": 0,
            "where": {"all": [
                {"field": "rating", "op": "ge", "number": 4},
                {"any": [
                    {"field": "genre", "op": "eq", "text": "rock"},
                    {"field": "genre", "op": "eq", "text": "Alternative"}
                ]},
                {"any": [
                    {"field": "last_played", "op": "is_missing"},
                    {"field": "last_played", "op": "older_than_days", "number": 90}
                ]}
            ]}
        })");
        const auto matches = [&](std::vector<int64_t> expected, int64_t instant, LibraryQueryScope scope = {},
            int limit = -1, int offset = 0)
        {
            std::shared_ptr<const TrackListData> rows;
            return EvaluatePredicateQuery(db, definition, scope, limit, offset, rows, instant) == MC_OK &&
                rows->ids == expected && rows->albumStarts.size() == rows->ids.size();
        };
        const auto files = LibraryQueryScope::ForSources({ 0 });
        if (!TEST_CHECK(matches({ 101, 103 }, now, files)) ||
            !TEST_CHECK(matches({ 101, 104, 103 }, now)) ||
            !TEST_CHECK(matches({ 101, 104, 103, 102 }, now + 1)))
        {
            return false;
        }

        definition["max_tracks"] = 2;
        if (!TEST_CHECK(matches({ 104 }, now, {}, 2, 1)) || !TEST_CHECK(matches({}, now, {}, 2, 2))) {
            return false;
        }
        definition["where"] = { { "field", "last_played" }, { "op", "in_last_days" }, { "number", 90 } };
        if (!TEST_CHECK(matches({ 102 }, now)) || !TEST_CHECK(matches({ 107 }, now + 1))) {
            return false;
        }
        definition["where"] = { { "field", "title" }, { "op", "contains" }, { "text", "a%_?[*]" } };
        if (!TEST_CHECK(matches({ 101 }, now))) {
            return false;
        }
        /* comma-joined display labels must not become extra predicate values. */
        definition["where"] = { { "field", "genre" }, { "op", "eq" }, { "text", "Rock, Alternative" } };
        if (!TEST_CHECK(matches({}, now))) {
            return false;
        }
        definition["where"] = { { "field", "artist" }, { "op", "eq" }, { "text", "Fixture Artist, Guest" } };
        if (!TEST_CHECK(matches({}, now))) {
            return false;
        }
        definition["where"]["text"] = "Guest";
        if (!TEST_CHECK(matches({ 101 }, now))) {
            return false;
        }
        definition["where"] = { { "op", "match_all" } };
        definition["order"] = "date_added_asc";
        return TEST_CHECK(matches({ 103, 101 }, now));
    }

    /* a canceled read must interrupt CPU work and stop waiting for a writer. */
    bool checkQueryCancellation(sqlite3* database) {
        std::stop_source cancel;
        cancel.request_stop();
        const auto canceled = cancel.get_token();
        sqlite3_stmt* rawStatement = nullptr;
        if (sqlite3_prepare_v2(database,
                "WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM n WHERE x<1000000) SELECT sum(x) FROM n",
                -1, &rawStatement, nullptr) != SQLITE_OK)
        {
            return false;
        }
        {
            musik::core::db::ScopedQueryCancellation control(database, canceled);
            const int result = sqlite3_step(rawStatement);
            sqlite3_finalize(rawStatement);
            if (result != SQLITE_INTERRUPT) {
                return false;
            }
        }
        const auto name =
            "sqlite-cancel-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db";
        sqlite3* writer = nullptr;
        sqlite3* reader = nullptr;
        bool passed = false;
        if (sqlite3_open(name.c_str(), &writer) == SQLITE_OK &&
            sqlite3_exec(writer, "CREATE TABLE values_table(id INTEGER); BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) ==
                SQLITE_OK &&
            sqlite3_open_v2(name.c_str(), &reader, SQLITE_OPEN_READONLY | SQLITE_OPEN_PRIVATECACHE, nullptr) ==
                SQLITE_OK)
        {
            musik::core::db::ScopedQueryCancellation control(reader, canceled);
            const auto start = std::chrono::steady_clock::now();
            sqlite3_stmt* statement = nullptr;
            const int result = sqlite3_prepare_v2(reader, "SELECT * FROM values_table", -1, &statement, nullptr);
            sqlite3_finalize(statement);
            passed = result == SQLITE_BUSY && std::chrono::steady_clock::now() - start < std::chrono::seconds(1);
        }
        sqlite3_close(reader);
        if (writer) {
            sqlite3_exec(writer, "ROLLBACK", nullptr, nullptr, nullptr);
        }
        sqlite3_close(writer);
        std::filesystem::remove(name);
        return passed;
    }

    /* Read inside an existing transaction so projection cleanup cannot accidentally commit the caller's
       work or reorder missing/multivalue metadata. */
    bool checkProjection(sqlite3* database) {
        const std::vector<std::string> fields = { "composer", MC_TRACK_FIELD_TITLE, "empty" };
        const int64_t ids[] = { firstTrack, hiddenTrack, missingTrack, secondTrack };
        const std::string text;
        const TrackPageQuery query(text, fields, 0, 4, ids);
        ProjectedTrackPage page;
        if (!query.Run(database, page) || sqlite3_get_autocommit(database) == 0 || page.names != fields ||
            page.rows.size() != 4)
        {
            return false;
        }
        /* a read-only pre-v14 library still uses unity as its absent tag. */
        const auto& gain = page.rows[0].replayGain;
        if (!gain || !gain->track_gain.present || gain->track_gain.value != -3.25f ||
            gain->track_peak.present || gain->album_gain.present || gain->album_peak.present ||
            page.rows[0].id != firstTrack ||
            page.rows[0].fields !=
                std::vector<std::vector<std::string>> { { "First", "Second" }, { "Ocean" }, { "" } } ||
            page.rows[1].id != hiddenTrack || !page.rows[1].fields[1].empty() || page.rows[2].id != missingTrack ||
            !page.rows[2].fields[1].empty() || page.rows[3].id != secondTrack ||
            page.rows[3].fields[1] != std::vector<std::string> { "Harbor" })
        {
            return false;
        }

        /* A caller's existing transaction remains open after a projected read. */
        if (sqlite3_exec(database, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
            return false;
        }
        const bool preserved = query.Run(database, page) && sqlite3_get_autocommit(database) == 0;
        sqlite3_exec(database, "ROLLBACK", nullptr, nullptr, nullptr);
        return preserved;
    }
}

/* Initialize an in-memory SQLite library and exercise the typed query implementation directly. */
int main() {
    if (!TEST_CHECK(checkPredicateQueries())) {
        return 1;
    }
    sqlite3* raw = nullptr;
    const auto opened = sqlite3_open(":memory:", &raw);
    const auto database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>(raw, sqlite3_close);
    if (opened != SQLITE_OK || musik::core::db::SqliteExtensions::Register(raw) != SQLITE_OK ||
        sqlite3_exec(raw, fixture, nullptr, nullptr, nullptr) != SQLITE_OK)
    {
        std::fputs("Could not create typed-query fixture\n", stderr);
        return 1;
    }
    if (!checkSearch(raw)) {
        std::fputs("Typed search failed\n", stderr);
        return 1;
    }
    if (!checkSourceSearch(raw)) {
        std::fputs("Source-scoped typed search failed\n", stderr);
        return 1;
    }
    if (!checkQueryCancellation(raw)) {
        std::fputs("SQLite cancellation failed\n", stderr);
        return 1;
    }
    if (!checkProjection(raw)) {
        std::fputs("Typed metadata projection failed\n", stderr);
        return 1;
    }
    if (!checkAlbumIdentity(raw)) {
        std::fputs("Album identity grouping failed\n", stderr);
        return 1;
    }
    return 0;
}
