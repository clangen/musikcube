#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/query/SourceListQuery.h>
#include "runtime-hardening-cases.h"
#include "../../support/ApiHost.h"
#include "../../support/check.h"
#include "../../support/DispatchWorker.h"
#include <musikcore/musikcore.hpp>
#include <musikcore/library/LibraryServices.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/db/Statement.h>

#include <atomic>
#include <fstream>
#include <future>
#include <chrono>
#include <condition_variable>
#include <mutex>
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

        /* hold the scan worker before filesystem/provider work, without depending on catalog size. */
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
        options.flags = MC_CONTEXT_START_LOCAL;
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
        auto started = musik::core::library::DefaultLocalService()->Indexer()->Started.Subscribe([&] {
            if (++starts == 2) {
                nextStarted();
            }
        });
        struct Events {
            unsigned cancelled = 0;
            unsigned finished = 0;
        } events;
        api::Indexer scanner(context);
        /* distinguish the cancelled scan from its newer successful rescan through the C callback. */
        const auto record = [](void* data, mc_indexer_event event, int) {
            auto& events = *static_cast<Events*>(data);
            if (event == MC_INDEXER_CANCELLED) {
                ++events.cancelled;
            } else if (event == MC_INDEXER_FINISHED) {
                ++events.finished;
            }
        };
        if (!TEST_CHECK(scanner.SetCallback(record, &events) == MC_OK) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_ALL) == MC_OK) || !TEST_CHECK(waitScan()) ||
            !TEST_CHECK(scanner.Cancel() == MC_OK))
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
        descriptions for loaded providers even when they had no catalog rows. */
        auto library = musik::core::library::DefaultLocalService();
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
        options.flags = MC_CONTEXT_START_LOCAL;
        std::optional<mc_result> saved;
        api::Context context(options);
        api::Indexer scanner(context);
        auto local = library::DefaultLocalService();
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
            local->CatalogDispatcher().Call([&] {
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
        auto started = indexer->Started.Subscribe([&] { owner = std::this_thread::get_id(); });
        auto progress = indexer->Progress.Subscribe([&](int count) {
            if (owner != std::this_thread::get_id()) {
                writerOnly = false;
            }
            if (count && !gated.exchange(true)) {
                firstWrite.set_value();
                resume.get_future().wait();
            }
        });
        std::promise<void> cancelled, finished;
        auto cancelEvent = indexer->Cancelled.Subscribe([&](int) { cancelled.set_value(); });
        auto finishEvent = indexer->Finished.Subscribe([&](int) { finished.set_value(); });
        if (!TEST_CHECK(scanner.AddPath(sdk::fs::pathToUtf8(media)) == MC_OK) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK)) {
            return false;
        }
        const bool bounded = readers == 1 || readAhead();
        firstWrite.get_future().wait();
        const bool full = readers == 1 || saturated();
        const auto browsable = trackCount();
        const auto result = scanner.Cancel();
        resume.set_value();
        cancelled.get_future().wait();
        if (!TEST_CHECK(bounded) || !TEST_CHECK(full) || !TEST_CHECK(browsable == 1) || !TEST_CHECK(result == MC_OK)) {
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
        if (!TEST_CHECK(scanner.AddPath(sdk::fs::pathToUtf8(last)) == MC_OK) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK)) {
            return false;
        }
        auto completion = finished.get_future();
        const bool blocked = lastEntered();
        const bool running = completion.wait_for(std::chrono::seconds(0)) == std::future_status::timeout;
        const auto library = context.GetLibrary();
        if (library) {
            api::SavePlaylistByIds(context, *library, 0, "During tag read", {},
                [&](mc_result status, int64_t, std::string_view) { saved = status; });
        }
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

        /* Reject a late statement after SQLite has inserted the track. The
        indexer must roll the whole file back and report that the scan ended. */
        finishEvent.Reset();
        if (local->CatalogDispatcher().Call([&] {
            return local->GetConnection().Execute(
                "CREATE TRIGGER reject_track BEFORE UPDATE OF album_id ON tracks "
                "WHEN NEW.filename LIKE '%rejected.scanfixture' BEGIN SELECT RAISE(ABORT,'test failure'); END") ==
                db::Okay ? MC_OK : MC_ERROR_IO;
        }) != MC_OK) {
            return false;
        }
        std::ofstream(media / "rejected.scanfixture").put('x');
        std::promise<void> failedScan;
        auto failed = indexer->Finished.Subscribe([&](int) { failedScan.set_value(); });
        return TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK) &&
            TEST_CHECK(failedScan.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready) &&
            TEST_CHECK(trackCount() == expected);
    }

    /* exercise cancellation admission, queue ordering, terminal state, reuse, and shutdown. */
    bool checkIndexerCancel() {
        using namespace musik::core;
        if (!TEST_CHECK(mc_indexer_cancel(nullptr) == MC_ERROR_INVALID_ARGUMENT)) {
            return false;
        }
        {
            auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
            options.services = MC_SERVICE_NONE;
            api::Context context(options);
            if (!TEST_CHECK(api::Indexer(context).Cancel() == MC_ERROR_UNSUPPORTED)) {
                return false;
            }
        }

        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_INDEXER;
        options.flags = MC_CONTEXT_START_LOCAL;
        api::Context context(options);
        api::Indexer scanner(context);
        auto* native = musik::core::library::DefaultLocalService()->Indexer();
        ScanGate gate;
        auto started = native->Started.Subscribe([&] {
            gate.Started();
        });
        std::atomic<bool> idleAtTerminal { true };
        auto cancelled = native->Cancelled.Subscribe([&](int) {
            if (native->GetState() != musik::core::Indexer::StateIdle) {
                idleAtTerminal = false;
            }
        });
        /* release a blocked worker before subscription/context destruction on every assertion failure. */
        struct ReleaseGate {
            /* unwind failed assertions without stranding a subscribed scan worker. */
            ~ReleaseGate() { this->gate.Release(true); }

            ScanGate& gate;
        } release { gate };
        struct Events {
            unsigned started = 0;
            unsigned finished = 0;
            unsigned cancelled = 0;
        } events;
        /* count lossless terminal events separately from coalescible progress notifications. */
        const auto record = [](void* data, mc_indexer_event event, int) {
            auto& events = *static_cast<Events*>(data);
            if (event == MC_INDEXER_STARTED) {
                ++events.started;
            }
            else if (event == MC_INDEXER_FINISHED) {
                ++events.finished;
            }
            else if (event == MC_INDEXER_CANCELLED) {
                ++events.cancelled;
            }
        };
        if (!TEST_CHECK(scanner.SetCallback(record, &events) == MC_OK)) {
            return false;
        }
        /* pump managed dispatch from real wakeups while enforcing the shared bounded deadline. */
        const auto await = [&](auto ready) {
            return AwaitTestHost(host, [&] {
                return context.Dispatch() == MC_OK && ready();
            });
        };

        const auto offThread = CallFromTestWorker(context.Get(), [&] {
            return mc_indexer_cancel(context.Get());
        });
        if (!TEST_CHECK(offThread == MC_OK) || !TEST_CHECK(scanner.Cancel() == MC_OK) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK) || !TEST_CHECK(gate.Wait(1)))
        {
            return false;
        }
        if (!TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_ALL) == MC_OK) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_REBUILD) == MC_OK) ||
            !TEST_CHECK(scanner.Cancel() == MC_OK) || !TEST_CHECK(scanner.Cancel() == MC_OK))
        {
            return false;
        }
        gate.Release();
        if (!TEST_CHECK(await([&] { return events.cancelled == 1; })) ||
            !TEST_CHECK(events.started == 1 && events.finished == 0) ||
            !TEST_CHECK(scanner.State() == MC_INDEXER_IDLE) || !TEST_CHECK(scanner.Cancel() == MC_OK))
        {
            return false;
        }

        /* a completed cancellation leaves the worker reusable. */
        if (!TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK) ||
            !TEST_CHECK(await([&] { return events.finished == 1; })) ||
            !TEST_CHECK(events.started == 2 && events.cancelled == 1))
        {
            return false;
        }

        /* a scan submitted after cancellation must survive while the cancelled scan still drains. */
        gate.Arm(3);
        if (!TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK) || !TEST_CHECK(gate.Wait(3)) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_REBUILD) == MC_OK) ||
            !TEST_CHECK(scanner.Cancel() == MC_OK) ||
            !TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK))
        {
            return false;
        }
        gate.Release();
        if (!TEST_CHECK(await([&] { return events.cancelled == 2 && events.finished == 2; })) ||
            !TEST_CHECK(events.started == 4) || !TEST_CHECK(scanner.State() == MC_INDEXER_IDLE) ||
            !TEST_CHECK(idleAtTerminal))
        {
            return false;
        }
        /* shutdown remains safe when cancellation is requested but has not yet drained. */
        gate.Arm(5);
        if (!TEST_CHECK(scanner.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK) || !TEST_CHECK(gate.Wait(5)) ||
            !TEST_CHECK(scanner.Cancel() == MC_OK))
        {
            return false;
        }
        gate.Release();
        return TEST_CHECK(context.Shutdown() == MC_OK) && TEST_CHECK(scanner.Cancel() == MC_ERROR_BUSY);
    }
}
