#include <musikcore/musikcore.hpp>
#include <musikcore/common/Filesystem.h>
#include "../../support/FatalScope.h"
#include "../../support/host-wakeup.h"
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

namespace {
    using namespace musik::core::api;
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;

    void require(bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "index gate: %s\n", message);
            std::abort();
        }
    }

    struct Events {
        bool waiting = false;
        bool checkpointCancelled = false;
        bool rollback = false;
        bool removed = false;
        std::optional<mc_result> terminal;

        static void MC_CALL Log(void* data, mc_log_level, mc_string_view tag, mc_string_view message) {
            auto& events = *static_cast<Events*>(data);
            if (std::string_view(tag.data, tag.length) == "index-gate") {
                const std::string_view text(message.data, message.length);
                events.waiting |= text == "waiting";
                events.checkpointCancelled |= text == "checkpoint cancelled";
                events.rollback |= text == "rolled back";
                events.removed |= text == "removed";
            }
        }
    };

    template<class Ready>
    void wait(Context& context, test_host_event& event, Ready ready) {
        const auto deadline = Clock::now() + 15s;
        while (!ready()) {
            require(context.Dispatch() == MC_OK, "dispatch");
            if (!ready()) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
                require(left > 0ms && test_host_event_wait_for(&event, static_cast<unsigned>(left.count())),
                    "operation completed before deadline");
            }
        }
    }

    void checkMetadataRescan(Context& context, Library& indexer, Events& events, test_host_event& event) {
        const auto library = context.GetLibrary();
        require(library.has_value(), "get indexed library");
        const auto scan = [&](bool withMood) {
            events = {};
            require(indexer.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_OK, "schedule metadata scan");
            wait(context, event, [&] {
                return events.terminal.has_value();
            });
            require(events.terminal == MC_OK, "metadata rescan failed");
            bool done = false;
            library->GetTrackPredicateQuerySchema(
                context, nullptr, [&](mc_result result, TrackPredicateQuerySchema schema, std::string_view) {
                    require(result == MC_OK, "read indexed fields");
                    const auto count =
                        std::count_if(schema.fields.begin(), schema.fields.end(), [](const PredicateField& field) {
                            return field.key == "tag:mood";
                        });
                    require(count == (withMood ? 1 : 0), "rescan replaces prior tag links");
                    require(schema.FindTest("tag:mood", MC_PRED_EQ) != nullptr, "absent tag stays editable");
                    done = true;
                });
            wait(context, event, [&] {
                return done;
            });
        };
        const auto check = [&](Predicate rule, size_t expected) {
            bool done = false;
            library->OpenTrackPredicateQuery(
                context, nullptr, { .predicate = std::move(rule) }, [&](mc_result result, TrackList tracks, std::string_view) {
                    require(result == MC_OK && tracks.Size() == expected, "match indexed values once per track");
                    done = true;
                });
            wait(context, event, [&] {
                return done;
            });
        };

        scan(true);
        const auto calm = Predicate::Equals("tag:mood", "calm");
        check(calm, 1);
        check(Predicate::Equals("tag:mood", "bright"), 1);
        check(Predicate::Not(calm), 0);
        check(Predicate::Equals("tag:play_count", "often"), 1);
        check(Predicate::AtLeast(MC_TRACK_FIELD_PLAY_COUNT, 1), 0);

        int64_t playlistId = 0;
        mc_playlist_create_options options = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
        options.name = "Calm";
        library->CreateSmartPlaylist(
            context, options, { .predicate = calm }, [&](mc_result result, int64_t id, std::string_view) {
                require(result == MC_OK && id > 0, "save indexed tag by name");
                playlistId = id;
            });
        wait(context, event, [&] {
            return playlistId > 0;
        });
        const auto reopen = [&](size_t expected) {
            bool done = false;
            library->OpenPlaylist(context, playlistId, [&](mc_result result, TrackList tracks, std::string_view) {
                require(result == MC_OK && tracks.Size() == expected, "saved rule follows rescans");
                done = true;
            });
            wait(context, event, [&] {
                return done;
            });
        };

        scan(false);
        check(Predicate::IsMissing("tag:mood"), 1);
        reopen(0);
        scan(true);
        reopen(1);
    }
}

/* only checkpointed tracks survive a cancelled or failed C-provider scan. */
int main(int argc, char** argv) {
    require(argc == 2, "expected indexer fixture mode");
    const std::string_view mode(argv[1]);
    const bool createFailure = mode == "create-fail";
    std::optional<FatalScope> fatal;
    if (createFailure || mode.starts_with("label-")) {
        fatal.emplace();
    }
#ifdef WIN32
    _putenv_s("MUSIKCORE_TEST_INDEX_MODE", createFailure ? "fail" : argv[1]);
#else
    setenv("MUSIKCORE_TEST_INDEX_MODE", createFailure ? "fail" : argv[1], 1);
#endif
    const bool cancel = mode == "cancel" || mode == "validation-cancel";
    const bool cacheRollback = mode == "cache-rollback";
    std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)> event(
        test_host_event_create(), test_host_event_destroy);
    require(bool(event), "create wakeup");
    Events events;
    auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_INDEXER;
    options.flags = MC_CONTEXT_ENABLE_LOGGING;
    options.wakeup = test_host_event_signal;
    options.wakeup_user_data = event.get();
    options.log = Events::Log;
    options.log_user_data = &events;
    Context context(options);
    const auto dataPath = musik::core::sdk::fs::pathFromUtf8(ReadPath(MC_PATH_DATA));
    const bool switchDuringScan = mode == "cancel";
    const auto directory = dataPath / (switchDuringScan ? "extra" : "1");
    const auto database = musik::core::sdk::fs::pathToUtf8(directory / "musik.db");
    if (mode == "database" || mode == "ignore") {
        /* reject the second track after the first has been checkpointed. */
        sqlite3* raw = nullptr;
        require(sqlite3_open(database.c_str(), &raw) == SQLITE_OK, "open fixture library");
        require(sqlite3_exec(raw,
            "CREATE TRIGGER reject_pending BEFORE INSERT ON tracks WHEN NEW.filename='pending' "
            "BEGIN SELECT RAISE(FAIL, 'injected failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK,
            "install failing write");
        require(sqlite3_close(raw) == SQLITE_OK, "close fixture library");
    }
    const auto media = dataPath / "media";
    auto primary = context.GetDefaultLocalLibrary();
    auto indexer = switchDuringScan
        ? Library::OpenLocal(context, musik::core::sdk::fs::pathToUtf8(directory), LibraryAccess::ReadWrite)
        : context.GetDefaultLocalLibrary();
    context.SetLibrary(indexer);

    std::optional<Listener> primaryListener;
    if (switchDuringScan) {
        primaryListener.emplace(primary.RegisterIndexerListener(context, [](const mc_indexer_event&) {
            require(false, "extra library sent scan events to the default library");
        }));
    }
    auto listener = indexer.RegisterIndexerListener(context, [&](const mc_indexer_event& notification) {
        if (notification.type == MC_INDEXER_FAILED) {
            events.terminal = notification.payload.result;
        }
        else if (notification.type == MC_INDEXER_CANCELLED || notification.type == MC_INDEXER_FINISHED) {
            events.terminal = notification.type == MC_INDEXER_CANCELLED ? MC_ERROR_CANCELLED : MC_OK;
        }
    });
    if (mode == "metadata-rescan") {
        checkMetadataRescan(context, indexer, events, *event);
        require(context.Close() == MC_OK, "close after rescanning");
        return 0;
    }
    std::optional<mc_result> completion;
    if (cacheRollback) {
        std::filesystem::create_directories(media);
        std::ofstream(media / "sibling.scanfixture").put('x');
        require(
            indexer.AddIndexerPath(context, musik::core::sdk::fs::pathToUtf8(media)) == MC_OK, "add local tag fixture");
    }
    else {
        const auto request =
            indexer.ScheduleScan(context, MC_INDEXER_SCAN_ALL, [&](mc_result result, std::string_view) {
                require(!completion, "scan completed twice");
                completion = result;
            });
        require(request != 0, "schedule gated scan");
    }
    const bool playlist = mode == "playlist" || mode == "playlist-validation";
    if (playlist) {
        wait(context, *event, [&] {
            return events.waiting;
        });
        mc_library* library = nullptr;
        require(mc_context_get_library(context.Get(), &library) == MC_OK, "get playlist library");
        bool done = false;
        mc_result saved = MC_ERROR_BUSY;
        struct Reply {
            bool& done;
            mc_result& status;
        } reply {
            .done = done,
            .status = saved,
        };
        mc_request_id request = 0;
        require(mc_library_save_playlist_async(
                    context.Get(), library, 0, "During scan", nullptr, 0,
                    [](mc_result result, int64_t, const mc_error*, void* data) {
                        auto& reply = *static_cast<Reply*>(data);
                        reply.status = result;
                        reply.done = true;
                    },
                    &reply, &request) == MC_OK,
            "submit empty playlist during paused scan");
        wait(context, *event, [&] {
            return done;
        });
        require(saved == MC_OK,
            "checkpoint must release the write lock before slow source i/o");
        mc_library_destroy(&library);
    }
    if (cancel || playlist) {
        wait(context, *event, [&] {
            return events.waiting;
        });
        if (switchDuringScan) {
            /* the provider is paused after its first checkpoint. switching the
            selection must leave its writer, events and completion on the extra library. */
            context.SetLibrary(primary);
            require(indexer.IndexerState(context) == MC_INDEXER_INDEXING &&
                    primary.IndexerState(context) != MC_INDEXER_INDEXING && !completion,
                "selection redirected or ended the active scan");
        }
        require(indexer.CancelScan(context) == MC_OK, "interrupt active source");
    }
    wait(context, *event, [&] {
        return events.terminal && events.rollback && (cacheRollback || completion);
    });
    const auto expected = cancel || playlist
        ? MC_ERROR_CANCELLED
        : (mode == "database" || mode == "ignore" ? MC_ERROR_IO : MC_ERROR_PLUGIN);
    require(events.terminal == expected && (cacheRollback || completion == expected),
        "scan event or request reported the wrong rollback result");
    require(!switchDuringScan || context.GetLibrary()->SameLibrary(primary), "scan changed the selection");
    require(mode != "cancel" || events.checkpointCancelled, "checkpoint reports cancellation after rollback");
    mc_result status = MC_ERROR_BUSY;
    size_t count = 0;
    indexer.OpenTrackSearch(context, TrackSearch {}, [&](mc_result result, TrackList tracks, std::string_view) {
        status = result;
        count = tracks.Size();
    });
    wait(context, *event, [&] { return status != MC_ERROR_BUSY; });
    require(status == MC_OK && count == (cacheRollback ? 2u : 1u), "only committed tracks survive rollback");
    if (mode == "validation-fail" || mode == "validation-cancel") {
        require(events.removed, "validation deleted the committed track before rollback");
    }
    /* the checkpointed record has track gain without album gain. */
    sqlite3* raw = nullptr;
    sqlite3_stmt* statement = nullptr;
    require(sqlite3_open_v2(database.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK,
        "open library for replay gain");
    require(sqlite3_prepare_v2(raw,
        "SELECT r.track_gain FROM replay_gain r JOIN tracks t ON t.id=r.track_id WHERE t.filename='committed' AND r.track_peak IS NULL",
        -1, &statement, nullptr) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW &&
        sqlite3_column_double(statement, 0) == 1.0, "preserve track-only replay gain");
    sqlite3_finalize(statement);
    require(sqlite3_prepare_v2(raw,
        "SELECT count(DISTINCT k.name) FROM tracks t "
        "JOIN track_meta tm ON tm.track_id=t.id "
        "JOIN meta_values v ON v.id=tm.meta_value_id "
        "JOIN meta_keys k ON k.id=v.meta_key_id "
        "WHERE t.filename='committed' AND k.name IN ('fixture_a','fixture_b') AND v.content='shared'",
        -1, &statement, nullptr) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW &&
        sqlite3_column_int(statement, 0) == 2, "preserve equal values under distinct metadata keys");
    sqlite3_finalize(statement);
    if (cacheRollback) {
        require(sqlite3_prepare_v2(raw,
            "SELECT count(*) FROM tracks t JOIN albums a ON a.id=t.album_id "
            "JOIN artists r ON r.id=t.visual_artist_id JOIN track_meta tm ON tm.track_id=t.id "
            "JOIN meta_values v ON v.id=tm.meta_value_id JOIN meta_keys k ON k.id=v.meta_key_id "
            "WHERE t.source_id=0 AND a.name='Shared' AND r.name='Fixture' AND k.name='session' "
            "AND v.content='Live' AND a.thumbnail_id=0 AND t.thumbnail_id=0",
            -1, &statement, nullptr) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW &&
            sqlite3_column_int(statement, 0) == 1, "local track resolves album, artist, and custom metadata after source rollback");
        sqlite3_finalize(statement);
        require(std::filesystem::is_empty(dataPath / "1" / "thumbs"), "rolled-back artwork file removed");

        /* a later file supplies the first committed cover for the existing track. */
        std::ofstream(media / "cover.scanfixture").put('x');
        events = {};
        require(indexer.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_OK, "schedule artwork scan");
        wait(context, *event, [&] { return events.terminal.has_value(); });
        require(events.terminal == MC_ERROR_PLUGIN, "expected source rollback during artwork scan");
        require(sqlite3_prepare_v2(raw,
            "SELECT count(*) FROM tracks t JOIN albums a ON a.id=t.album_id "
            "JOIN thumbnails h ON h.id=a.thumbnail_id WHERE t.source_id=0 AND a.name='Shared' "
            "AND h.id=t.thumbnail_id AND h.filesize=2",
            -1, &statement, nullptr) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW &&
            sqlite3_column_int(statement, 0) == 2, "later artwork reaches both tracks and their album");
        sqlite3_finalize(statement);
    }
    sqlite3_close(raw);
    require(context.Close() == MC_OK, "unload source after scan stops");

    if (createFailure) {
        /* a failed source must terminate before another scan can remove its tracks. */
#ifdef WIN32
        _putenv_s("MUSIKCORE_TEST_INDEX_MODE", "create-fail");
#else
        setenv("MUSIKCORE_TEST_INDEX_MODE", "create-fail", 1);
#endif
        events = {};
        Context reopened(options);
        require(false, "failed source unexpectedly allowed startup");
    }
}
