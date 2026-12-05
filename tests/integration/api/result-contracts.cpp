#include <musikcore/musikcore.hpp>
#include <musikcore/plugin/library-operation.h>
#include "host-wakeup.h"
#include <sqlite3.h>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>

void TestFailNextAllocation();

namespace {
    namespace api = musik::core::api;
    const std::string unicode = "音楽 — Björk 🎵";
    const std::string longTitle(65536, 'x');

    /* Keep edge metadata and ownership transitions in one scenario so truncation, shifted rows, and
       dangling views are caught at the public boundary. */
    bool check(const char* root) {
        /* SQL fixture setup deliberately bypasses indexing: API readers must
           preserve values that ordinary tag readers might normalize first. */
        sqlite3* raw = nullptr;
        if (sqlite3_open((std::string(root) + "/musik.db").c_str(), &raw) != SQLITE_OK) return false;
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(raw, sqlite3_close);
        if (sqlite3_exec(raw,
                "CREATE TABLE IF NOT EXISTS replay_gain(track_id INTEGER PRIMARY KEY, track_gain REAL, track_peak REAL, album_gain REAL, album_peak REAL);"
                "INSERT INTO replay_gain(track_id,track_gain) VALUES(2,-7.5);"
                "CREATE TABLE tracks(id INTEGER PRIMARY KEY, title TEXT, visible INTEGER, duration INTEGER,"
                "visual_artist_id INTEGER, album_id INTEGER, visual_genre_id INTEGER, disc INTEGER, track INTEGER);"
                "INSERT INTO tracks VALUES(1,'',1,2,1,1,1,1,1),(2,'',1,1,1,1,1,1,2),"
                "(3,'',1,3,0,2,1,1,1),(4,'Hidden',0,4,1,2,1,1,2);"
                "ALTER TABLE tracks ADD COLUMN rating INTEGER DEFAULT 0;"
                "ALTER TABLE tracks ADD COLUMN source_id INTEGER DEFAULT 0;"
            "ALTER TABLE tracks ADD COLUMN last_played TEXT DEFAULT NULL;"
            "ALTER TABLE tracks ADD COLUMN play_count INTEGER DEFAULT 0;"
                "CREATE TABLE artists(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO artists VALUES(1,'Artist');"
                "CREATE TABLE albums(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO albums VALUES(1,'A'),(2,'B');"
                "CREATE TABLE genres(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO genres VALUES(1,'Genre');"
                "CREATE TABLE meta_keys(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO meta_keys "
                "VALUES(1,'empty'),(2,'multi'),(3,'year');"
                "CREATE TABLE meta_values(id INTEGER PRIMARY KEY,meta_key_id INTEGER,sort_order INTEGER,content TEXT);"
                "INSERT INTO meta_values VALUES(1,1,0,''),(2,2,0,'First'),(3,2,1,'Second'),(4,3,0,'1995');"
                "CREATE TABLE track_meta(track_id INTEGER,meta_value_id INTEGER); INSERT INTO track_meta "
                "VALUES(1,1),(1,2),(1,3),(2,4);",
                nullptr, nullptr, nullptr) != SQLITE_OK)
        {
            return false;
        }
        if (sqlite3_exec(raw,
            "ALTER TABLE artists ADD COLUMN sort_order INTEGER DEFAULT 0;"
            "ALTER TABLE albums ADD COLUMN sort_order INTEGER DEFAULT 0;"
            "ALTER TABLE genres ADD COLUMN sort_order INTEGER DEFAULT 0;"
            "CREATE VIEW extended_metadata AS SELECT tracks.id,tracks.source_id,meta_values.id AS meta_value_id,"
            "meta_keys.name AS key,meta_values.content AS value FROM tracks JOIN track_meta ON tracks.id=track_meta.track_id "
            "JOIN meta_values ON meta_values.id=track_meta.meta_value_id JOIN meta_keys ON meta_keys.id=meta_values.meta_key_id;",
            nullptr, nullptr, nullptr) != SQLITE_OK) return false;
        /* Bound UTF-8 and 64 KiB text detect truncation and byte/character length
           confusion without embedding large values in SQL source text. */
        sqlite3_stmt* insert = nullptr;
        if (sqlite3_prepare_v2(raw, "UPDATE tracks SET title=? WHERE id=?", -1, &insert, nullptr) != SQLITE_OK) return false;
        const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(insert, sqlite3_finalize);
        for (int id = 1; id <= 2; ++id) {
            const auto& title = id == 1 ? unicode : longTitle;
            if (sqlite3_bind_text64(insert, 1, title.data(), title.size(), SQLITE_STATIC, SQLITE_UTF8) != SQLITE_OK ||
                sqlite3_bind_int(insert, 2, id) != SQLITE_OK || sqlite3_step(insert) != SQLITE_DONE ||
                sqlite3_reset(insert) != SQLITE_OK) return false;
        }

        std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)> event(test_host_event_create(), test_host_event_destroy);
        if (!event) return false;
        api::TrackList search, ordered;
        api::TrackPage page;
        api::TrackRef reference;
        unsigned calls = 0;
        mc_result status = MC_ERROR_INTERNAL;
        std::string failureMessage;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        options.wakeup = test_host_event_signal;
        options.wakeup_user_data = event.get();
        options.track_query_default_limit = 2;
        options.track_query_max_limit = 3;
        api::Context context(options);
        api::Library library(root);
        /* Keep callback count/status beside the owned payload so a successful
           wait cannot hide duplicate delivery or a stale page from an error. */
        const auto receive = [&](mc_result result, api::TrackPage value, std::string_view message) {
            ++calls;
            status = result;
            failureMessage.assign(message.empty() ? "" : message.data(), message.size());
            page = std::move(value);
        };

        /* A wakeup is only a scheduling signal; dispatch and assert this
           operation's expected callback count before reading its page. */
        const auto dispatch = [&](unsigned expected) {
            return test_host_event_wait(event.get()) && context.Dispatch() == MC_OK && calls == expected;
        };

        struct SearchReply {
            unsigned& calls;
            mc_result& status;
            api::TrackList& tracks;
            std::thread::id owner = std::this_thread::get_id();
            bool ownerThread = false;
        } searchReply { calls, status, search };
        const mc_track_search_completion_fn receiveSearch = [](mc_result result, mc_track_list* value,
            const mc_error*, void* data) {
            auto& reply = *static_cast<SearchReply*>(data);
            ++reply.calls;
            reply.ownerThread = reply.owner == std::this_thread::get_id();
            reply.status = result;
            reply.tracks = api::TrackList(value);
        };
        auto searchOptions = mc_track_search MC_TRACK_SEARCH_DEFAULT;
        searchOptions.order = UINT32_MAX;
        mc_request_id searchRequest = 1;
        if (mc_library_open_track_search_async(context.Get(), library.Get(), &searchOptions, receiveSearch,
                &searchReply, &searchRequest) != MC_ERROR_UNSUPPORTED || searchRequest != 0 || calls != 0)
        {
            return false;
        }

        /* legacy callers may send only the prefix; its omitted fields use the
        named SDK defaults before the typed request is executed. */
        searchOptions.struct_size = sizeof(searchOptions.struct_size);
        if (mc_library_open_track_search_async(context.Get(), library.Get(), &searchOptions, receiveSearch,
                &searchReply, &searchRequest) != MC_OK || searchRequest == 0 || !dispatch(1) ||
            !searchReply.ownerThread || status != MC_OK || search.Size() != 3 || search.Id(0) != 1 ||
            search.AlbumDurationSeconds(0) != 3)
        {
            return false;
        }

        if (mc_library_open_track_search_async(context.Get(), library.Get(), &searchOptions, receiveSearch,
                &searchReply, &searchRequest) != MC_OK || searchRequest == 0)
        {
            return false;
        }
        auto emptySources = mc_library_source_filter MC_LIBRARY_SOURCE_FILTER_DEFAULT;
        auto emptyScope = mc_library_scope MC_LIBRARY_SCOPE_DEFAULT;
        emptyScope.sources = &emptySources;
        library.SetScope(emptyScope);
        if (!dispatch(2) || !searchReply.ownerThread || status != MC_ERROR_CANCELLED || search) {
            return false;
        }
        library.ClearScope();
        calls = 0;

        struct PageReply {
            decltype(receive)& callback;
        } pageReply { receive };
        const auto receivePage = [](mc_result status, const mc_library_query_result* result,
            const mc_error*, void* data) {
            auto& reply = *static_cast<PageReply*>(data);
            const auto* page = result && result->operation == MC_LIBRARY_OPERATION_QUERY_TRACKS ? result : nullptr;
            reply.callback(status, api::TrackPage(page ? static_cast<mc_track_page*>(page->payload) : nullptr), {});
        };
        const mc_string_view title = { MC_TRACK_FIELD_TITLE, sizeof(MC_TRACK_FIELD_TITLE) - 1 };
        auto projection = mc_track_query MC_TRACK_QUERY_DEFAULT;
        projection.fields = &title;
        projection.field_count = 1;
        projection.limit = 2;
        auto typed = mc_library_request MC_LIBRARY_REQUEST_DEFAULT;
        typed.operation = MC_LIBRARY_OPERATION_QUERY_TRACKS;
        typed.payload = &projection;
        typed.payload_size = sizeof(projection) - 1;
        typed.scope = &emptyScope;
        mc_request_id pageRequest = 1;
        if (mc_library_submit_operation_async(context.Get(), library.Get(), &typed, receivePage, &pageReply, &pageRequest) !=
                MC_ERROR_INVALID_ARGUMENT || pageRequest != 0 || calls != 0)
        {
            return false;
        }
        typed.payload_size = sizeof(projection);
        pageRequest = 1;
        if (mc_library_submit_operation_async(nullptr, library.Get(), &typed,
                receivePage, &pageReply, &pageRequest) != MC_ERROR_INVALID_ARGUMENT || pageRequest != 0 || calls != 0)
        {
            return false;
        }
        if (musik::core::api::SubmitOperation(context, library, typed, receivePage, &pageReply, &pageRequest) != MC_OK ||
            pageRequest == 0 || !dispatch(1) || status != MC_OK || !page || page.Size() != 0 || page.Total() != 0)
        {
            return false;
        }
        calls = 0;

        /* Missing and explicit-empty metadata must remain distinguishable so
           bindings can represent absence without guessing from string length. */
        api::QueryTracks(context, library, { {}, { MC_TRACK_FIELD_TITLE, "empty", "multi", "missing" } }, receive);
        if (!dispatch(1) || status != MC_OK || page.Size() != 2 || page.Total() != 3 ||
            page.Track(0).Title() != unicode || page.Track(1).Title() != longTitle ||
            page.Value(0, 1).data() == nullptr || !page.Value(0, 1).empty() || page.ValueCount(0, 2) != 2 ||
            page.Value(0, 2, 1) != "Second" || page.Value(0, 3).data() || page.Value(SIZE_MAX, 0).data() ||
            page.Value(0, SIZE_MAX).data())
        {
            return false;
        }
        /* Retain a view now and use it after replacing all page owners below;
           copying the strings here would conceal a broken view lifetime. */
        auto retained = page.Track(0);

        /* explicit catalog handles support categories on a read-only connection. */
        struct FieldState { unsigned* calls; mc_result* status; bool found; } fieldState { &calls, &status, false };
        mc_request_id fieldRequest = 0;
        const auto fieldsCallback = [](mc_result result, const mc_string_view* fields, size_t count,
            const mc_error*, void* data) {
            auto& state = *static_cast<FieldState*>(data);
            ++*state.calls; *state.status = result;
            for (size_t i = 0; i < count; ++i) {
                if (std::string_view(fields[i].data, fields[i].length) == "year") state.found = true;
            }
        };
        auto next = calls + 1;
        if (mc_library_list_category_fields_async(context.Get(), library.Get(), fieldsCallback, &fieldState, &fieldRequest) != MC_OK ||
            !dispatch(next) || status != MC_OK || !fieldState.found) return false;
        api::RelatedCategoriesQuery categoryQuery;
        categoryQuery.field = "year";
        categoryQuery.filter.selections = { { "artist", 1 } };
        categoryQuery.anchorKey = 4;
        api::CategoryPage categoryPage;
        next = calls + 1;
        api::GetRelatedCategories(context, library, categoryQuery, [&](mc_result result, api::CategoryPage value, std::string_view) {
            ++calls; status = result; categoryPage = std::move(value);
        });
        if (!dispatch(next) || status != MC_OK || categoryPage.total != 1 || categoryPage.anchorIndex != 0 ||
            categoryPage.entries.size() != 1 || categoryPage.entries[0].key != 4 || categoryPage.entries[0].value != "1995") return false;
        const auto missingPath = std::string(root) + "/missing-catalog";
        api::Library missing(missingPath);
        next = calls + 1;
        api::GetRelatedCategories(context, missing, categoryQuery, [&](mc_result result, api::CategoryPage, std::string_view) {
            ++calls; status = result;
        });
        if (!dispatch(next) || status != MC_ERROR_IO || std::filesystem::exists(missingPath)) return false;

        /* Album boundaries/durations belong to the result snapshot, rather
           than being recomputed from each later page of current metadata. */
        api::OpenTrackSearch(context, library, {}, [&](mc_result result, api::TrackList value, std::string_view) {
            ++calls;
            status = result;
            search = std::move(value);
        });
        if (!dispatch(5) || status != MC_OK || search.Size() != 3 || search.Id(0) != 1 || search.Id(1) != 2 ||
            search.Id(2) != 3 || !search.StartsAlbum(0) || search.StartsAlbum(1) || !search.StartsAlbum(2) ||
            search.AlbumDurationSeconds(0) != 3 || search.AlbumDurationSeconds(2) != 3) return false;
        /* Reordered duplicates and a nonexistent positive ID detect SQL order
           leaking through the public result's saved membership. */
        api::TrackList byDuration;
        api::OpenTrackSearch(context, library, { {}, MC_TRACK_SEARCH_DURATION },
            [&](mc_result result, api::TrackList value, std::string_view) {
                ++calls;
                status = result;
                byDuration = std::move(value);
            });
        if (!dispatch(6) || status != MC_OK || byDuration.Size() != 3 ||
            byDuration.Id(0) != 2 || byDuration.Id(1) != 1 || byDuration.Id(2) != 3)
        {
            return false;
        }

        reference = search.Ref(0);
        const int64_t ids[] = {2, 1, 2, 999, 3};
        ordered = api::MakeTrackList(library, ids, 5);
        for (const auto offset : {size_t{0}, size_t{3}, size_t{5}, SIZE_MAX}) {
            const auto expected = calls + 1;
            api::ReadTracks(context, ordered, {offset, 3, {MC_TRACK_FIELD_TITLE}}, receive);
            if (!dispatch(expected) || status != MC_OK || page.Total() != 5) {
                return false;
            }
            /* Maximum-sized pages must preserve duplicates, not deduplicate
               to match the SQL IN result that implements the read. */
            if (offset == 0 && (page.Size() != 3 || page.Id(0) != 2 || page.Id(1) != 1 || page.Id(2) != 2 ||
                page.Track(0).Title() != longTitle || page.Track(1).Title() != unicode ||
                !page.Track(0).ReplayGain() || page.Track(0).ReplayGain()->track_gain.value != -7.5f ||
                page.Track(1).ReplayGain() || !page.Track(2).ReplayGain() || page.Track(2).ReplayGain()->track_gain.value != -7.5f)) return false;
            /* A missing row keeps its position; the following empty title
               remains a real value rather than being treated as missing. */
            if (offset == 3 && (page.Size() != 2 || page.Id(0) != 999 || page.Value(0, 0).data() || page.Track(0).ReplayGain() ||
                page.Id(1) != 3 || !page.Value(1, 0).empty() || !page.Value(1, 0).data())) return false;
            /* Out-of-range offsets produce an empty page without wrapping. */
            if (offset >= 5 && page.Size()) return false;
        }

        /* Empty reads still describe their projection, allowing callers to
           inspect a successful page uniformly without a special null result. */
        const auto empty = api::MakeTrackList(library, nullptr, 0);
        auto expected = calls + 1;
        api::ReadTracks(context, empty, {0, 0, {MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ALBUM}}, receive);
        if (!dispatch(expected) || status != MC_OK || page.Size() || page.Total() != 0 || page.FieldCount() != 2) {
            return false;
        }
        /* Release inputs before dispatch: accepted work must retain everything
           it needs, and a zero limit must use the context default of two. */
        expected = calls + 1;
        api::ReadTracks(context, ordered, {}, receive);
        ordered = {};
        library = api::Library(static_cast<mc_library*>(nullptr));
        if (!dispatch(expected) || status != MC_OK || page.Size() != 2 || page.Id(0) != 2) return false;

        /* Fail only after the C page is ready, targeting the wrapper's shared
           owner allocation. It must release the page and report one failure. */
        expected = calls + 1;
        api::ReadTrack(context, reference, receive);
        if (!test_host_event_wait(event.get())) return false;
        TestFailNextAllocation();
        if (context.Dispatch() != MC_OK || calls != expected || status != MC_ERROR_INTERNAL || page) return false;

        /* Hide a track after taking the snapshot: direct lookup becomes absent,
           while range reads keep the old slot and album summary unchanged. */
        if (sqlite3_exec(raw, "UPDATE tracks SET visible=0 WHERE id=1", nullptr, nullptr, nullptr) != SQLITE_OK) return false;
        expected = calls + 1;
        api::ReadTrack(context, reference, receive);
        if (!dispatch(expected) || status != MC_ERROR_NOT_FOUND || page) return false;
        /* the public callback must retain the requested action and precise
        status reason after the borrowed native error has been destroyed. */
        if (failureMessage != "Read track details: The requested item was not found") {
            return false;
        }
        expected = calls + 1;
        api::ReadTracks(context, search, {0, 3, {MC_TRACK_FIELD_TITLE}}, receive);
        if (!dispatch(expected) || status != MC_OK || page.Size() != 3 || page.Id(0) != 1 || page.Total() != 3 ||
            page.Value(0, 0).data() || search.AlbumDurationSeconds(0) != 3)
        {
            return false;
        }
        api::Library reopened(root);
        expected = calls + 1;
        api::QueryTracks(context, reopened, { {}, { MC_TRACK_FIELD_TITLE }, 100, 2 }, receive);
        if (!dispatch(expected) || status != MC_OK || page.Size() != 0 || page.Total() != 2) {
            return false;
        }
        /* The same browse filter must select the same tracks for projected
           pages and stable playback results, including regex and category IDs. */
        reopened.SelectSources({ 0 });
        api::LibraryFilter browse { "^Artist$", MC_TRACK_SEARCH_REGEX,
            { { "album", 1 }, { "year", 4 }, { "rating", 0 } } };
        browse.selections.push_back({ "album", 2 });
        browse.selections.push_back({ "year", 4 });
        for (int64_t key = 1000; key < 2000; ++key) {
            browse.selections.push_back({ "year", key });
        }
        api::TrackQuery filtered;
        filtered.filter = browse;
        expected = calls + 1;
        api::QueryTracks(context, reopened, filtered, receive);
        if (!dispatch(expected) || status != MC_OK || page.Total() != 1 || page.Size() != 1 || page.Id(0) != 2) {
            return false;
        }
        expected = calls + 1;
        api::TrackList matching;
        api::TrackSearch filteredSearch { browse, MC_TRACK_SEARCH_ALBUM };
        api::OpenTrackSearch(
            context, reopened, filteredSearch, [&](mc_result result, api::TrackList value, std::string_view) {
                ++calls;
                status = result;
                matching = std::move(value);
            });
        if (!dispatch(expected) || status != MC_OK || matching.Size() != 1 || matching.Id(0) != 2) {
            return false;
        }
        for (const auto order : { MC_TRACK_SEARCH_RATING_ASC, MC_TRACK_SEARCH_RATING_DESC,
                 MC_TRACK_SEARCH_PLAY_COUNT_ASC, MC_TRACK_SEARCH_PLAY_COUNT_DESC,
                 MC_TRACK_SEARCH_LAST_PLAYED_ASC, MC_TRACK_SEARCH_LAST_PLAYED_DESC }) {
            api::TrackSearch orderedSearch { {}, static_cast<mc_track_search_order>(order) };
            api::TrackList orderedValues;
            expected = calls + 1;
            api::OpenTrackSearch(context, reopened, orderedSearch, [&](mc_result result, api::TrackList value, std::string_view) {
                ++calls; status = result; orderedValues = std::move(value);
            });
            if (!dispatch(expected) || status != MC_OK || orderedValues.Size() != 2 ||
                orderedValues.Id(0) != 2 || orderedValues.Id(1) != 3) return false;
        }
        reopened.ClearScope();
        /* Corrupt backend data must report IO instead of publishing zero,
           which callers reserve as the missing/invalid identity sentinel. */
        if (sqlite3_exec(raw,
                "INSERT INTO tracks(id,title,visible,duration,visual_artist_id,album_id,visual_genre_id,disc,track) "
                "VALUES(0,'Invalid ID',1,1,1,1,1,1,0)",
                nullptr, nullptr, nullptr) != SQLITE_OK)
        {
            return false;
        }
        expected = calls + 1;
        api::QueryTracks(context, reopened, {}, receive);
        if (!dispatch(expected) || status != MC_ERROR_IO || page) return false;
        if (failureMessage != "Read track details: A read, write, or connection operation failed") {
            return false;
        }
        /* Successful shutdown and removal of the final explicit page owner
           must not invalidate the retained view's immutable metadata. */
        if (context.Shutdown() != MC_OK) return false;
        page = {};
        return retained.Title() == unicode && retained.Value("multi", 1) == "Second";
    }
}
/* Run the result-lifetime contract against an isolated database and report unexpected exceptions. */
int main(int argc, char** argv) {
    try { if (argc == 2 && check(argv[1])) return 0; }
    catch (const std::exception& error) { std::fprintf(stderr, "Result contract exception: %s\n", error.what()); }
    std::fputs("Stable result, page, and wrapper lifetime contract failed\n", stderr);
    return 1;
}
