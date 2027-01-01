#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/query/SourceListQuery.h>
#include "runtime-hardening-cases.h"
#include "../../support/ApiHost.h"
#include "../../support/check.h"
#include "../../support/DispatchWorker.h"
#include <musikcore/musikcore.hpp>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/db/Statement.h>

#include <atomic>
#include <fstream>
#include <future>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#include <optional>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace runtime_tests {
    namespace {
        class FixtureModule {
        public:
            explicit FixtureModule(const char* id) {
                for (const auto& plugin : musik::core::plugin::ListPlugins()) {
                    if (plugin.id == id) {
#ifdef _WIN32
                        this->handle = LoadLibraryW(musik::core::sdk::fs::pathFromUtf8(plugin.filename).c_str());
#else
                        this->handle = dlopen(plugin.filename.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
                        break;
                    }
                }
            }

            ~FixtureModule() {
                if (this->handle) {
#ifdef _WIN32
                    FreeLibrary(this->handle);
#else
                    dlclose(this->handle);
#endif
                }
            }

            template<class T>
            T Symbol(const char* name) const {
#ifdef _WIN32
                return this->handle ? reinterpret_cast<T>(GetProcAddress(this->handle, name)) : nullptr;
#else
                return this->handle ? reinterpret_cast<T>(dlsym(this->handle, name)) : nullptr;
#endif
            }

        private:
#ifdef _WIN32
            HMODULE handle = nullptr;
#else
            void* handle = nullptr;
#endif
        };

        /* hold the scan worker before filesystem/provider work, without depending on library size. */
        class ScanGate {
            public:
                /* stop only the armed scan at its worker boundary and announce every start. */
                void Started() {
                    std::unique_lock lock(this->mutex);
                    ++this->starts;
                    this->changed.notify_all();
                    if (this->starts == this->blockAt) {
                        this->changed.wait(lock, [&] {
                            return this->released >= this->starts || this->closing;
                        });
                    }
                }

                /* bound the caller's wait for the selected scan to reach the gate. */
                bool Wait(unsigned count) {
                    std::unique_lock lock(this->mutex);
                    return this->changed.wait_for(lock, std::chrono::seconds(5), [&] {
                        return this->starts >= count;
                    });
                }

                /* select a later scan boundary without blocking intervening completed work. */
                void Arm(unsigned count) {
                    std::lock_guard lock(this->mutex);
                    this->blockAt = count;
                }

                /* release the current worker, or all future waits during failure cleanup. */
                void Release(bool closing = false) {
                    std::lock_guard lock(this->mutex);
                    this->released = this->starts;
                    this->closing = closing;
                    this->changed.notify_all();
                }

            private:
                std::mutex mutex;
                std::condition_variable changed;
                unsigned starts = 0;
                unsigned blockAt = 1;
                unsigned released = 0;
                bool closing = false;
        };
    }

    /* prove that a provider interrupt cannot overlap the next scan's flag reset. */
    bool checkIndexerProviderCancel() {
        using namespace musik::core;
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_INDEXER;
        api::Context context(options);
        using Wait = bool (*)();
        using Signal = void (*)();
        FixtureModule fixture("org.musikcube.test.runtime-indexer");
        auto waitScan = fixture.Symbol<Wait>("indexer_fixture_wait_scan");
        auto fenced = fixture.Symbol<Wait>("indexer_fixture_fenced");
        auto nextStarted = fixture.Symbol<Signal>("indexer_fixture_next_started");
        if (!TEST_CHECK(waitScan && fenced && nextStarted)) {
            return false;
        }
        unsigned starts = 0;
        auto scanner = context.GetDefaultLocalLibrary();
        const auto library = scanner.Get()->instance->Service();
        auto* native = library->Indexer();
        auto started = native->Events.Subscribe([&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_STARTED && ++starts == 2) {
                nextStarted();
            }
        });
        struct Events {
            unsigned cancelled = 0;
            unsigned finished = 0;
        } events;
        /* distinguish the cancelled scan from its newer successful rescan. */
        auto listener = scanner.RegisterIndexerListener(context, [&events](const mc_indexer_event& notification) {
            if (notification.type == MC_INDEXER_CANCELLED) {
                ++events.cancelled;
            } else if (notification.type == MC_INDEXER_FINISHED) {
                ++events.finished;
            }
        });
        if (!TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_OK) || !TEST_CHECK(waitScan()) ||
            !TEST_CHECK(scanner.CancelScan(context) == MC_OK))
        {
            return false;
        }
        const bool drained = AwaitTestHost(host, [&] {
            return context.Dispatch() == MC_OK && events.cancelled == 1 && events.finished == 1;
        });
        if (!TEST_CHECK(drained) || !TEST_CHECK(fenced())) {
            return false;
        }
        /* source discovery can be constructed after shutdown. it must retain
        descriptions for loaded providers even when they had no library rows. */
        const auto sources = library->Sources();
        if (!TEST_CHECK(!sources.empty())) {
            return false;
        }
        started.Reset();
        if (!TEST_CHECK(context.Shutdown() == MC_OK)) {
            return false;
        }
        db::Connection database;
        if (!TEST_CHECK(database.Open(":memory:") == db::Okay)) {
            return false;
        }
        library::LocalLibraryService::CreateDatabase(database);
        library::query::SourceListQuery discovery(library);
        if (!TEST_CHECK(discovery.Run(database))) {
            return false;
        }
        for (const auto& source : sources) {
            if (!TEST_CHECK(std::any_of(discovery.GetResult().begin(), discovery.GetResult().end(),
                    [&](const auto& entry) {
                        return entry.id == source.first && entry.label == source.second;
                    })))
            {
                return false;
            }
        }
        return true;
    }

    bool checkFileScan(int readers) {
        using namespace musik::core;
        const auto media = sdk::fs::pathFromUtf8(api::ReadPath(MC_PATH_DATA)) / "file-scan";
        std::filesystem::create_directories(media);
        int files = 12;
        for (int i = 0; i < files; ++i) {
            std::ofstream(media / ((readers > 1 ? "bounded-" : "") + std::to_string(i) + ".scanfixture")).put('x');
        }
#ifndef _WIN32
        const auto album = media.parent_path() / "linked-album";
        std::filesystem::create_directories(album);
        std::ofstream(album / "linked.scanfixture").put('x');
        std::filesystem::create_directory_symlink(album, media / "album");
        std::filesystem::create_directory_symlink(media, album / "back-to-root");
        ++files;
#endif
        auto settings = api::Settings(MC_SETTINGS_APPLICATION);
        settings.SetInt(MC_SETTING_KEY_INDEXER_THREAD_COUNT, readers);
        settings.SetInt(MC_SETTING_KEY_INDEXER_TRANSACTION_INTERVAL, 1);
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_INDEXER;
        std::optional<mc_result> saved;
        std::optional<mc_result> failure, status;
        int64_t playlistId = 0;
        api::Context context(options);
        auto scanner = context.GetDefaultLocalLibrary();
        auto local = std::static_pointer_cast<library::LocalLibraryService>(scanner.Get()->instance->Service());
        auto* indexer = local->Indexer();
        FixtureModule fixture("org.musikcube.test.runtime-tag");
        auto readAhead = fixture.Symbol<bool (*)()>("tag_fixture_check_read_ahead");
        auto saturated = fixture.Symbol<bool (*)()>("tag_fixture_saturated");
        auto lastEntered = fixture.Symbol<bool (*)()>("tag_fixture_wait_last");
        auto release = fixture.Symbol<void (*)()>("tag_fixture_release");
        if (!TEST_CHECK(readAhead && saturated && lastEntered && release)) {
            return false;
        }
        const auto trackCount = [&] {
            int64_t count = -1;
            local->Dispatcher().Call([&] {
                db::Statement query("SELECT count(*) FROM tracks WHERE source_id=0", local->GetConnection());
                count = query.Step() == db::Row ? query.ColumnInt64(0) : -1;
                return MC_OK;
            });
            return count;
        };
        std::promise<void> firstWrite, resume;
        std::atomic<bool> gated = false;
        std::atomic<bool> writerOnly = true;
        std::thread::id owner;
        std::promise<void> cancelled, finished;
        auto scan = indexer->Events.Subscribe([&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_STARTED) {
                owner = std::this_thread::get_id();
            }
            else if (event.type == MC_INDEXER_PROGRESS) {
                if (owner != std::this_thread::get_id()) {
                    writerOnly = false;
                }
                if (event.payload.updates && !gated.exchange(true)) {
                    firstWrite.set_value();
                    resume.get_future().wait();
                }
            }
            else if (event.type == MC_INDEXER_CANCELLED) {
                cancelled.set_value();
            }
            else if (event.type == MC_INDEXER_FINISHED) {
                finished.set_value();
            }
        });
        if (!TEST_CHECK(scanner.AddIndexerPath(context, sdk::fs::pathToUtf8(media)) == MC_OK)) {
            return false;
        }
        const bool bounded = readers == 1 || readAhead();
        firstWrite.get_future().wait();
        const bool full = readers == 1 || saturated();
        const auto browsable = trackCount();
        const auto result = scanner.CancelScan(context);
        resume.set_value();
        cancelled.get_future().wait();
        if (!TEST_CHECK(bounded) || !TEST_CHECK(full) || !TEST_CHECK(browsable == 1) || !TEST_CHECK(result == MC_OK)) {
            return false;
        }
        int64_t originalId = 0;
        if (!TEST_CHECK(local->Dispatcher().Call([&] {
            db::Statement track("SELECT id FROM tracks WHERE source_id=0", local->GetConnection());
            if (track.Step() != db::Row) {
                return MC_ERROR_IO;
            }
            originalId = track.ColumnInt64(0);
            return MC_OK;
        }) == MC_OK)) {
            return false;
        }

        /* the remaining tracks fit in one batch. waiting for the last tag reader
        must release the writer even though the track count is below the checkpoint interval. */
        settings.SetInt(MC_SETTING_KEY_INDEXER_TRANSACTION_INTERVAL, files + 3);
        const auto last = media.parent_path() / "last-root";
        std::filesystem::create_directories(last);
        if (readers == 1) {
            /* the fixture blocks on whichever file the directory returns second. */
            std::ofstream(last / "serial-a.scanfixture").put('x');
            std::ofstream(last / "serial-b.scanfixture").put('x');
        }
        else {
            std::ofstream(last / "last.scanfixture").put('x');
        }
        if (!TEST_CHECK(scanner.AddIndexerPath(context, sdk::fs::pathToUtf8(last)) == MC_OK)) {
            return false;
        }
        auto completion = finished.get_future();
        const bool blocked = lastEntered();
        const bool running = completion.wait_for(std::chrono::seconds(0)) == std::future_status::timeout;
        scanner.SavePlaylistByIds(context, 0, "During tag read", { originalId },
            [&](mc_result status, int64_t id, std::string_view) {
                saved = status;
                playlistId = id;
            });
        const bool savedWhileReading = AwaitTestHost(host, [&] {
            return context.Dispatch() == MC_OK && saved.has_value();
        });
        const auto beforeLast = trackCount();
        const bool stillReading = completion.wait_for(std::chrono::seconds(0)) == std::future_status::timeout;
        release();
        completion.wait();
        const auto expected = files + (readers == 1 ? 2 : 1);
        if (!TEST_CHECK(blocked && running && beforeLast >= files && beforeLast < expected) ||
            !TEST_CHECK(savedWhileReading && saved == MC_OK && stillReading) ||
            !TEST_CHECK(writerOnly.load() && trackCount() == expected))
        {
            return false;
        }

        scan.Reset();

        /* cancelling removal leaves unchanged files with the old root ID.
        re-adding the same directory must retain the rated track and its playlist. */
        const auto mediaPath = sdk::fs::pathToUtf8(media);
        const auto original = scanner.IndexerPaths(context);
        db::Connection other;
        if (!TEST_CHECK(other.Open(local->GetDatabaseFilename()) == db::Okay)) {
            return false;
        }
        {
            db::ScopedTransaction busy(other);
            if (!TEST_CHECK(scanner.RemoveIndexerPath(context, mediaPath) == MC_ERROR_BUSY) ||
                !TEST_CHECK(scanner.IndexerPaths(context) == original))
            {
                return false;
            }
        }
        mc_result rated = MC_ERROR_INTERNAL;
        const auto track = scanner.MakeTrackList(&originalId, 1).Ref(0);
        const auto rating = track.SetRating(context, MC_TRACK_RATING_MAX,
            [&](mc_result result, std::string_view) { rated = result; });
        if (!TEST_CHECK(context.Wait(rating) == MC_OK && rated == MC_OK)) {
            return false;
        }

        /* the missing track's ID matches the rated track in its low 32 bits.
        removing it must preserve the rated track and playlist entry. */
        const auto missingId = originalId + (int64_t { 1 } << 32);
        {
            db::Statement missing(
                "INSERT INTO tracks(id, filename, path_id) "
                "SELECT ?, filename || '.missing', path_id FROM tracks WHERE id=?",
                other);
            missing.BindInt64(0, missingId);
            missing.BindInt64(1, originalId);
            if (!TEST_CHECK(missing.Step() == db::Done && other.LastModifiedRowCount() == 1)) {
                return false;
            }
        }

        /* editing indexer paths must preserve tracks from an unavailable provider. */
        constexpr int absentSource = 1234;
        {
            db::Statement insert(
                "INSERT INTO tracks(source_id, filename, external_id) VALUES(?, 'fixture://track', 'track')", other);
            insert.BindInt32(0, absentSource);
            if (!TEST_CHECK(insert.Step() == db::Done)) {
                return false;
            }
        }

        ScanGate gate;
        std::promise<void> restored;
        auto changes = indexer->Events.Subscribe([&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_STARTED) {
                gate.Started();
            }
            else if (event.type == MC_INDEXER_FINISHED) {
                restored.set_value();
            }
        });
        const bool requested = scanner.RemoveIndexerPath(context, mediaPath) == MC_OK && gate.Wait(1) &&
            scanner.CancelScan(context) == MC_OK && scanner.AddIndexerPath(context, mediaPath) == MC_OK;
        gate.Release(true);
        if (!TEST_CHECK(requested)) {
            return false;
        }
        restored.get_future().wait();
        changes.Reset();

        db::Statement removed("SELECT id FROM tracks WHERE id=?", other);
        removed.BindInt64(0, missingId);
        if (!TEST_CHECK(removed.Step() == db::Done)) {
            return false;
        }
        {
            db::Statement preserved("SELECT 1 FROM tracks WHERE source_id=? AND external_id='track'", other);
            preserved.BindInt32(0, absentSource);
            if (!TEST_CHECK(preserved.Step() == db::Row)) {
                return false;
            }
        }
        if (!TEST_CHECK(trackCount() == expected) || !TEST_CHECK(local->Dispatcher().Call([&] {
            db::Statement retained(
                "SELECT 1 FROM tracks t JOIN paths p ON p.id=t.path_id "
                "JOIN playlist_tracks pt ON pt.track_external_id=t.external_id "
                "WHERE t.id=? AND t.rating=? AND pt.playlist_id=?", local->GetConnection());
            retained.BindInt64(0, originalId);
            retained.BindInt32(1, MC_TRACK_RATING_MAX);
            retained.BindInt64(2, playlistId);
            return retained.Step() == db::Row ? MC_OK : MC_ERROR_IO;
        }) == MC_OK)) {
            return false;
        }

        /* reject a late statement after SQLite has inserted the track. the
        scanner must roll the file back and report the same error on both channels. */
        if (local->Dispatcher().Call([&] {
            return local->GetConnection().Execute(
                "CREATE TRIGGER reject_track BEFORE UPDATE OF album_id ON tracks "
                "WHEN NEW.filename LIKE '%rejected.scanfixture' BEGIN SELECT RAISE(ABORT,'test failure'); END") ==
                db::Okay ? MC_OK : MC_ERROR_IO;
        }) != MC_OK) {
            return false;
        }
        std::ofstream(media / "rejected.scanfixture").put('x');
        auto failed = scanner.RegisterIndexerListener(context, [&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_FAILED) {
                failure = event.payload.result;
            }
        });
        const auto request = scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL,
            [&](mc_result result, std::string_view) { status = result; });
        return TEST_CHECK(request != 0) && TEST_CHECK(AwaitTestHost(host, [&] {
            return context.Dispatch() == MC_OK && status && failure;
        })) && TEST_CHECK(status == MC_ERROR_IO && failure == status && trackCount() == expected);
    }

    bool checkIndexerDelivery() {
        using namespace musik::core;
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_INDEXER;
        api::Context context(options);
        auto scanner = context.GetDefaultLocalLibrary();
        auto* native = scanner.Get()->instance->Service()->Indexer();
        using Samples = std::vector<std::pair<mc_indexer_event_type, int64_t>>;
        Samples first, second;
        const auto observe = [&](Samples& samples) {
            return scanner.RegisterIndexerListener(context, [&](const mc_indexer_event& event) {
                samples.emplace_back(event.type, event.payload.updates);
            });
        };
        auto a = observe(first);
        auto b = observe(second);
        /* hold dispatch across two bursts separated by a scan boundary. */
        mc_indexer_event event = MC_INDEXER_EVENT_DEFAULT;
        for (int i = 1; i <= 1000; ++i) {
            if (i == 501) {
                event.type = MC_INDEXER_FINISHED;
                native->Events.Publish(event);
                event.type = MC_INDEXER_STARTED;
                event.payload.updates = 0;
                native->Events.Publish(event);
            }
            event.type = MC_INDEXER_PROGRESS;
            event.payload.updates = i;
            native->Events.Publish(event);
        }
        const Samples expected {
            { MC_INDEXER_PROGRESS, 500 },
            { MC_INDEXER_FINISHED, 500 },
            { MC_INDEXER_STARTED, 0 },
            { MC_INDEXER_PROGRESS, 1000 },
        };
        return TEST_CHECK(context.Dispatch() == MC_OK) && TEST_CHECK(first.size() == expected.size()) &&
            TEST_CHECK(first == expected && second == expected);
    }

    bool checkIndexerAllocation(mc_indexer_event_type failure) {
        using namespace musik::core;
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_INDEXER;
        std::vector<mc_result> results;
        api::Context context(options);
        auto scanner = context.GetDefaultLocalLibrary();
        auto* native = scanner.Get()->instance->Service()->Indexer();
        std::promise<void> attempted;
        auto observer = native->Events.Subscribe([&](const mc_indexer_event& event) {
            if (event.type == failure) {
                attempted.set_value();
                throw std::bad_alloc();
            }
        });
        if (!TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL,
                [&](mc_result result, std::string_view) { results.push_back(result); }) != 0))
        {
            return false;
        }
        attempted.get_future().wait();
        return TEST_CHECK(failure == MC_INDEXER_PROGRESS) && TEST_CHECK(AwaitTestHost(host, [&] {
            return context.Dispatch() == MC_OK && !results.empty();
        })) && TEST_CHECK(results.size() == 1 && results.front() == MC_OK);
    }

    /* exercise cancellation admission, queue ordering, terminal state, reuse, and shutdown. */
    bool checkIndexerCancel() {
        using namespace musik::core;
        if (!TEST_CHECK(mc_library_indexer_cancel(nullptr, nullptr) == MC_ERROR_INVALID_ARGUMENT)) {
            return false;
        }
        {
            auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
            options.services = MC_SERVICE_NONE;
            api::Context context(options);
            mc_library* library = nullptr;
            if (!TEST_CHECK(mc_context_get_default_local_library(context.Get(), &library) == MC_ERROR_UNSUPPORTED)) {
                return false;
            }
        }

        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_INDEXER;
        std::vector<mc_result> results;
        api::Context context(options);
        auto scanner = context.GetDefaultLocalLibrary();
        auto* native = scanner.Get()->instance->Service()->Indexer();
        struct Events {
            unsigned started = 0;
            unsigned finished = 0;
            unsigned cancelled = 0;
        } events;
        /* count lossless terminal events separately from coalescible progress notifications. */
        auto listener = scanner.RegisterIndexerListener(context, [&events](const mc_indexer_event& notification) {
            if (notification.type == MC_INDEXER_STARTED) {
                ++events.started;
            }
            else if (notification.type == MC_INDEXER_FINISHED) {
                ++events.finished;
            }
            else if (notification.type == MC_INDEXER_CANCELLED) {
                ++events.cancelled;
            }
        });
        ScanGate gate;
        std::atomic<bool> idleAtTerminal { true };
        auto observe = native->Events.Subscribe([&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_STARTED) {
                gate.Started();
            }
            else if (event.type == MC_INDEXER_CANCELLED && native->GetState() != Indexer::StateIdle) {
                idleAtTerminal = false;
            }
        });
        /* release a blocked worker before subscription/context destruction on every assertion failure. */
        struct ReleaseGate {
            /* unwind failed assertions without stranding a subscribed scan worker. */
            ~ReleaseGate() { this->gate.Release(true); }

            ScanGate& gate;
        } release { gate };
        /* pump managed dispatch from real wakeups while enforcing the shared bounded deadline. */
        const auto await = [&](auto ready) {
            return AwaitTestHost(host, [&] {
                return context.Dispatch() == MC_OK && ready();
            });
        };

        const auto schedule = [&] {
            return scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL,
                [&](mc_result result, std::string_view) { results.push_back(result); });
        };
        const auto offThread = CallFromTestWorker(context.Get(), [&] {
            return mc_library_indexer_cancel(context.Get(), scanner.Get());
        });
        if (!TEST_CHECK(offThread == MC_OK) || !TEST_CHECK(scanner.CancelScan(context) == MC_OK) ||
            !TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_OK) || !TEST_CHECK(gate.Wait(1)))
        {
            return false;
        }
        const auto first = schedule();
        const auto second = schedule();
        if (!TEST_CHECK(first && second && first != second && context.Cancel(first) == MC_ERROR_IN_FLIGHT) ||
            !TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_REBUILD) == MC_OK) ||
            !TEST_CHECK(scanner.CancelScan(context) == MC_OK) || !TEST_CHECK(scanner.CancelScan(context) == MC_OK))
        {
            return false;
        }
        gate.Release();
        if (!TEST_CHECK(await([&] { return events.cancelled == 1 && results.size() == 2; })) ||
            !TEST_CHECK(results[0] == MC_ERROR_CANCELLED && results[1] == MC_ERROR_CANCELLED) ||
            !TEST_CHECK(events.started == 1 && events.finished == 0) ||
            !TEST_CHECK(scanner.IndexerState(context) == MC_INDEXER_IDLE) || !TEST_CHECK(scanner.CancelScan(context) == MC_OK))
        {
            return false;
        }

        /* a completed cancellation leaves the worker reusable. */
        if (!TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_OK) ||
            !TEST_CHECK(await([&] { return events.finished == 1; })) ||
            !TEST_CHECK(events.started == 2 && events.cancelled == 1))
        {
            return false;
        }

        /* a scan submitted after cancellation must survive while the cancelled scan still drains. */
        gate.Arm(3);
        if (!TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_OK) || !TEST_CHECK(gate.Wait(3)) ||
            !TEST_CHECK(scanner.ScheduleScan(context, MC_INDEXER_REBUILD) == MC_OK) ||
            !TEST_CHECK(scanner.CancelScan(context) == MC_OK) ||
            !TEST_CHECK(schedule() && schedule()))
        {
            return false;
        }
        gate.Release();
        if (!TEST_CHECK(await([&] { return events.cancelled == 2 && events.finished == 2 && results.size() == 4; })) ||
            !TEST_CHECK(results[2] == MC_OK && results[3] == MC_OK) ||
            !TEST_CHECK(events.started == 4) || !TEST_CHECK(scanner.IndexerState(context) == MC_INDEXER_IDLE) ||
            !TEST_CHECK(idleAtTerminal))
        {
            return false;
        }
        /* shutdown remains safe when cancellation is requested but has not yet drained. */
        gate.Arm(5);
        if (!TEST_CHECK(schedule() != 0) || !TEST_CHECK(gate.Wait(5)) ||
            !TEST_CHECK(scanner.CancelScan(context) == MC_OK))
        {
            return false;
        }
        gate.Release();
        return TEST_CHECK(context.Shutdown() == MC_OK) && TEST_CHECK(scanner.CancelScan(context) == MC_ERROR_BUSY) &&
            TEST_CHECK(events.started == 4 && events.finished == 2 && events.cancelled == 2) &&
            TEST_CHECK(results.size() == 5) &&
            TEST_CHECK(results.back() == MC_ERROR_CANCELLED || results.back() == MC_ERROR_OUTCOME_UNKNOWN);
    }
}
