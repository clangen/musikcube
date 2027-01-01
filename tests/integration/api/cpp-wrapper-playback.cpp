#include <musikcore/api-impl/sdk/library-handles.h>
#include "cpp-wrapper-cases.h"
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <musikcore/audio/PlaybackDestination.h>
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/api-impl/sdk/uri-player.h>
#include <musikcore/musikcore.hpp>
#include "../../support/TestTransport.h"
#include "../../support/CoreRuntime.h"
#include <musikcore/message-queue.hpp>
#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/db/Statement.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <limits>
#include <future>
#include <mutex>
#include <set>
#include <thread>

namespace wrapper_tests {
    /* Report the failing playback assertion's source line without hiding the violated contract behind a
       crash. */
    static bool playbackFailure(int line) {
        std::fprintf(stderr, "Playback API contract failed at line %d\n", line);
        return false;
    }

    class LibraryGate final : public musik::core::library::query::QueryBase {
    public:
        std::string Name() override { return "PlaybackStateGate"; }
        std::promise<void> entered;
        std::promise<void> release;

    private:
        bool OnRun(musik::core::db::Connection&) override {
            this->entered.set_value();
            this->release.get_future().wait();
            return true;
        }
    };

    class SeedPlaybackTrack final : public musik::core::library::query::QueryBase {
    public:
        std::string Name() override { return "SeedPlaybackTrack"; }

    private:
        bool OnRun(musik::core::db::Connection& database) override {
            musik::core::db::Statement insert("INSERT INTO tracks(id, filename) VALUES (1, 'explicit.wav')", database);
            return insert.Step() == musik::core::db::Done;
        }
    };

    /* Drive the real playback adapter with fake output so stale row actions, thread violations, and
       queue-state drift are detected without hardware. */
    bool checkPlaybackCommands(CoreRuntime& host) {
        using namespace musik::core;
        {
            ffi::UriPlayer player;
            mc_player_snapshot snapshot = MC_PLAYER_SNAPSHOT_DEFAULT;
            mc_subscription* registration = nullptr;
            if (player.Subscribe([](void*, const mc_player_event*) {}, nullptr, &registration) != MC_ERROR_UNSUPPORTED ||
                player.Control(ffi::PlayerCommand::Volume, 0.5) != MC_OK ||
                player.Snapshot(snapshot) != MC_OK || snapshot.volume != 0.5 || player.Close() != MC_OK)
            {
                return playbackFailure(__LINE__);
            }
        }
        const auto local = host.DefaultLocalService();
        const auto source = host.OpenFixtureLibrary();
        if (!source) return playbackFailure(__LINE__);
        api::TrackList result;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        options.wakeup = query_test_wakeup;
        api::Context context(options);
        const auto wakes = query_test_wakeup_count();
        source->OpenTrackSearch(context, api::TrackSearch{ { "Fixture Artist" } },
            [&](mc_result status, api::TrackList tracks, std::string_view) {
                if (status == MC_OK) result = std::move(tracks);
            });
        if (!query_test_wait_for_wakeup(wakes + 1) || context.Dispatch() != MC_OK || result.Size() != 2) return playbackFailure(__LINE__);

        Settings::ForComponent(musik::core::prefs::components::Settings)
            ->SetBool(musik::core::prefs::keys::SaveSessionOnExit, false);

        /* the player can reuse one metadata snapshot for two successive queue
        occurrences. the application's queue observer must still move the highlight. */
        {
            auto appMessages = std::make_shared<runtime::MessageQueue>();
            const auto output = std::make_shared<TestTransport>();
            audio::LocalPlaybackService service(host.Queue(), local, output);
            service.Initialize();
            auto selection = std::make_shared<audio::PlaybackDestination>(appMessages, &service);
            mc_playback* handle = nullptr;
            if (mc_playback::Open(*context.Get(), selection, &handle) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            api::Playback playback(handle);
            /* a worker command for the previous destination must not reach either
            player after the owner switches away and back before dispatch. */
            service.SetPosition(17.5);
            if (service.GetPosition() != 17.5) {
                return playbackFailure(__LINE__);
            }
            using Remote = library::RemoteLibraryService;
            const auto remote = std::make_shared<Remote>("Playback", nullptr, LibraryService::Scope::Shared, [] {
                return Remote::ConnectionOptions {
                    .host = "127.0.0.1",
                };
            });
            const auto wake = query_test_wakeup_count();
            auto command = std::async(std::launch::async, [&] { return playback.SetVolume(0.125); });
            const bool switched = query_test_wait_for_wakeup(wake + 1) &&
                selection->SelectRemote(remote) == MC_OK && selection->SelectLocal() == MC_OK;
            context.Dispatch();
            if (!switched || command.get() != MC_ERROR_STALE_SNAPSHOT || output->volume == 0.125 ||
                service.GetPosition() != output->position) {
                return playbackFailure(__LINE__);
            }

            const std::array ids { result.Id(0), result.Id(0) };
            const auto duplicates = source->MakeTrackList(ids.data(), ids.size());
            if (playback.Play(duplicates, 0) != MC_OK ||
                !host.Await([&] { return output->starts == 1; }))
            {
                return playbackFailure(__LINE__);
            }
            output->PlaybackEvent.Publish(audio::PlaybackState::Prepared, output->activeStreamId);
            host.Dispatch();
            host.Dispatch();
            appMessages->Dispatch();

            const auto before = playback.Queue();
            unsigned notifications = 0;
            auto queueListener = playback.RegisterQueueListener([&](const mc_play_queue_event&) { ++notifications; });
            if (!before || before->CurrentIndex() != 0 || !playback.CurrentTrack() ||
                playback.PlayQueueEntry(*before, 1) != MC_OK)
            {
                return playbackFailure(__LINE__);
            }
            output->PlaybackEvent.Publish(audio::PlaybackState::Prepared, output->activeStreamId);
            host.Dispatch();
            host.Dispatch();
            appMessages->Dispatch();
            const auto after = playback.Queue();
            if (!after || after->CurrentIndex() != 1 || !after->SameEntries(*before) || notifications != 1) {
                std::fprintf(stderr, "duplicate queue row advance produced %u notifications\n", notifications);
                return playbackFailure(__LINE__);
            }
        }

        /* let the writer finish without dispatching. a stop or close in this
        gap must still cancel the queued start, even if the writer survives. */
        {
            auto output = std::make_shared<TestTransport>();
            output->Stop();
            output->holdStartup = true;
            audio::LocalPlaybackService service(host.Queue(), local, output);
            service.Initialize();
            api::Context writerContext(options);
            const auto dispatch = [&] {
                if (writerContext.Dispatch() != MC_OK) {
                    return false;
                }
                host.Dispatch();
                return true;
            };
            if (!dispatch()) {
                return playbackFailure(__LINE__);
            }
            auto playback = OpenFixturePlayback(*writerContext.Get(), service);
            std::weak_ptr<LibraryService> writer;
            {
                const auto library = api::Library::OpenLocal(
                    writerContext, api::ReadPath(MC_PATH_DATA) + "/explicit-playback", api::LibraryAccess::ReadWrite);
                const auto& instance = library.Get()->instance;
                writer = instance->Service();
                auto seed = std::make_shared<SeedPlaybackTrack>();
                if (!instance->Service()->EnqueueAndWait(seed) || seed->GetStatus() != db::IQuery::Finished) {
                    return playbackFailure(__LINE__);
                }
                const int64_t id = 1;
                auto tracks = library.MakeTrackList(&id, 1);
                const auto start = [&] {
                    return playback.Play(tracks, 0) == MC_OK &&
                        instance->Dispatcher().Call([] { return MC_OK; }) == MC_OK;
                };
                if (!start() || output->starts || playback.Control(MC_PLAYBACK_STOP) != MC_OK) {
                    return playbackFailure(__LINE__);
                }
                if (!dispatch() || output->starts || !start() ||
                    playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) != MC_OK)
                {
                    return playbackFailure(__LINE__);
                }
                if (!dispatch() || output->starts != 1 || service.Queue().Count() != 2) {
                    return playbackFailure(__LINE__);
                }
                for (const auto stream : { audio::StreamState::Buffering, audio::StreamState::Buffered }) {
                    output->stream = stream;
                    if (playback.ReplaceQueue(result) != MC_OK || playback.HotSwapQueue(result, 0) != MC_OK ||
                        service.Queue().CurrentIndex() != audio::PlaybackQueue::NoPosition || output->starts != 1)
                    {
                        return playbackFailure(__LINE__);
                    }
                }
                output->StreamEvent.Publish(output->stream, output->Uri(), output->activeStreamId);
                if (!dispatch()) {
                    return playbackFailure(__LINE__);
                }
                const auto detached = playback.CurrentTrack();
                if (!detached || !detached->GetLibrary().SameLibrary(library) || playback.Queue()->CurrentIndex() != SIZE_MAX) {
                    return playbackFailure(__LINE__);
                }
                /* An output change must restart the detached stream, even
                   though every row in the new queue belongs to another library. */
                const auto uri = output->Uri();
                output->holdStartup = false;
                output->state = audio::PlaybackState::Paused;
                output->position = 7.5;
                if (api::ReloadOutput(host.Engine()) != MC_OK ||
                    !host.Await([&] { return output->starts == 2; }) || output->Uri() != uri ||
                    output->state != audio::PlaybackState::Paused || output->position != 7.5 ||
                    playback.Queue()->CurrentIndex() != SIZE_MAX)
                {
                    return playbackFailure(__LINE__);
                }
                service.Stop();
                output->StreamEvent.Publish(audio::StreamState::Destroyed, output->Uri(), output->activeStreamId);
                playback.ClearQueue();
                {
                    audio::LocalPlaybackService closing(host.Queue(), local, output);
                    closing.Initialize();
                    auto closingPlayback = OpenFixturePlayback(*writerContext.Get(), closing);
                    if (closingPlayback.Play(tracks, 0) != MC_OK ||
                        instance->Dispatcher().Call([] { return MC_OK; }) != MC_OK)
                    {
                        return playbackFailure(__LINE__);
                    }
                }
                if (!dispatch()) {
                    return playbackFailure(__LINE__);
                }
            }
            if (output->starts != 2 || writer.expired() || writerContext.Close() != MC_OK || !writer.expired()) {
                return playbackFailure(__LINE__);
            }
        }

        /* a slow library query cannot turn a snapshot getter into a metadata wait. */
        {
            const auto output = std::make_shared<TestTransport>();
            output->duration = -1;
            audio::LocalPlaybackService service(host.Queue(), local, output);
            auto playback = OpenFixturePlayback(*context.Get(), service);
            if (playback.ReplaceQueue(result) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            service.Queue().Select(service.Queue().TokenAt(0), 0);
            const auto gate = std::make_shared<LibraryGate>();
            auto entered = gate->entered.get_future();
            if (!local->Enqueue(gate)) {
                return playbackFailure(__LINE__);
            }
            const bool running = entered.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            std::promise<void> returned;
            auto finished = returned.get_future();
            bool responsive = false;
            std::thread release([&] {
                responsive = finished.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
                gate->release.set_value();
            });
            const auto playbackState = playback.State();
            returned.set_value();
            release.join();
            if (!running || !responsive || !playbackState) {
                std::fprintf(stderr, "playback state waited for local metadata\n");
                return playbackFailure(__LINE__);
            }
        }

        /* a restored queue must retain its library across snapshots and edits. */
        {
            const auto output = std::make_shared<TestTransport>();
            audio::LocalPlaybackService restored(host.Queue(), local, output);
            auto playback = OpenFixturePlayback(*context.Get(), restored);
            const std::array ids { result.Id(0), result.Id(1) };
            const auto source = musik::core::ffi::CreateLibrary(local);
            restored.Queue().RestoreEntries({
                { .id = ids[0], .library = source, .uuid = {} },
                { .id = ids[1], .library = source, .uuid = {} },
            });
            auto before = playback.Queue();
            auto tracks = before->Tracks();
            bool loaded = false;
            const auto wake = query_test_wakeup_count();
            tracks.Read(context, {}, [&](mc_result status, api::TrackPage, std::string_view) {
                loaded = status == MC_OK;
            });
            if (!query_test_wait_for_wakeup(wake + 1) || context.Dispatch() != MC_OK || !loaded ||
                playback.Move(*before, 0, 1) != MC_OK)
            {
                return playbackFailure(__LINE__);
            }
            auto after = playback.Queue()->Tracks();
            if (!after.CachedTrack(1, { MC_TRACK_FIELD_TITLE })) {
                std::fprintf(stderr, "restored queue lost cached metadata after reorder\n");
                return playbackFailure(__LINE__);
            }
            /* appending from another handle to that library must not replace the queue's warmed cache. */
            const auto other = host.OpenFixtureLibrary();
            const auto appended = other->MakeTrackList(ids.data(), ids.size());
            if (playback.UseTrack(appended.Ref(0), MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
                !playback.Queue()->Tracks().CachedTrack(1, { MC_TRACK_FIELD_TITLE }))
            {
                return playbackFailure(__LINE__);
            }
        }

        /* scanner completion invalidates old cached values, not a user's pending Play. */
        const auto publish = [&](mc_indexer_event_type type) {
            mc_indexer_event event = MC_INDEXER_EVENT_DEFAULT;
            event.type = type;
            if (type == MC_INDEXER_FAILED) {
                event.payload.result = MC_ERROR_IO;
            }
            local->Indexer()->Events.Publish(event);
        };
        for (const auto outcome : { MC_INDEXER_FINISHED, MC_INDEXER_CANCELLED, MC_INDEXER_FAILED }) {
            const auto output = std::make_shared<TestTransport>();
            audio::LocalPlaybackService service(host.Queue(), local, output);
            service.Initialize();
            host.Dispatch();
            auto playback = OpenFixturePlayback(*context.Get(), service);
            const auto gate = std::make_shared<LibraryGate>();
            auto entered = gate->entered.get_future();
            if (!local->Enqueue(gate)) {
                return playbackFailure(__LINE__);
            }
            const bool running = entered.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            const auto accepted = playback.Play(result, 0);
            publish(outcome);
            gate->release.set_value();
            if (!running || accepted != MC_OK || !host.Await([&] { return output->starts == 1; })) {
                std::fprintf(stderr, "indexer completion discarded a pending playback start\n");
                return playbackFailure(__LINE__);
            }
            /* the first stream notification still needs the snapshot that was
            resolved for this start, even when another scan finishes first. */
            publish(MC_INDEXER_FINISHED);
            output->state = audio::PlaybackState::Prepared;
            output->stream = audio::StreamState::Buffered;
            output->StreamEvent.Publish(output->stream, output->uri, output->activeStreamId);
            output->PlaybackEvent.Publish(output->state, output->activeStreamId);
            host.Dispatch();
            const auto metadata = playback.CurrentTrackMetadata();
            if (!metadata || metadata->Id() != result.Id(0)) {
                std::fprintf(stderr, "prepared playback lost its track metadata after an indexer scan\n");
                return playbackFailure(__LINE__);
            }
        }

        db::Connection database;
        if (database.Open(local->GetDatabaseFilename()) != db::Okay) return playbackFailure(__LINE__);
        const auto editFixture = [&](const char* sql) {
            db::Statement edit(sql, database);
            edit.BindInt64(0, result.Id(1));
            return edit.Step() == db::Done;
        };
        if (!editFixture("CREATE TEMP TABLE saved_track AS SELECT t.id,t.title,t.duration,t.external_id,t.disc,t.track, "
                "a.id AS album_id,a.name AS album,g.id AS genre_id,g.name AS genre FROM tracks t "
                "JOIN albums a ON a.id=t.album_id JOIN genres g ON g.id=t.visual_genre_id WHERE t.id=?") ||
            !editFixture("CREATE TEMP TABLE saved_gain AS SELECT * FROM replay_gain WHERE track_id=?"))
        {
            return playbackFailure(__LINE__);
        }

        /* prepending a result must keep the playing occurrence when the same IDs appear twice. */
        {
            auto transport = std::make_shared<TestTransport>();
            audio::LocalPlaybackService service(host.Queue(), local, transport);
            host.Dispatch();
            auto playback = OpenFixturePlayback(*context.Get(), service);
            if (playback.Play(result, 1) != MC_OK ||
                !host.Await([&] { return service.Queue().CurrentIndex() == 1; }) || playback.InsertResult(result, MC_PLAYBACK_TRACK_PREPEND) != MC_OK ||
                !host.Await([&] { return service.Queue().CurrentIndex() == 3; }))
            {
                return playbackFailure(__LINE__);
            }
            const std::vector<int64_t> expected { result.Id(0), result.Id(1), result.Id(0), result.Id(1) };
            const auto snapshot = playback.Queue();
            size_t count = 0;
            const auto ids = snapshot->Ids(count);
            if (!ids || count != expected.size() || !std::equal(expected.begin(), expected.end(), ids)) {
                return playbackFailure(__LINE__);
            }
        }

        /* hold startup before its playback-state transition so output reload always overlaps the
        pending stream, independently of decoder speed and host scheduling. */
        for (const auto mode : { audio::ITransport::StartMode::Immediate, audio::ITransport::StartMode::Wait }) {
            for (const auto stream : { musik::core::audio::StreamState::Buffering, musik::core::audio::StreamState::Buffered }) {
                const auto reloadTransport = std::make_shared<TestTransport>();
                audio::LocalPlaybackService reloadService(host.Queue(), local, reloadTransport);
                host.Dispatch();
                auto reloadPlayback = OpenFixturePlayback(*context.Get(), reloadService);
                reloadTransport->holdStartup = true;
                if (reloadPlayback.Play(result, 1) != MC_OK ||
                    !host.Await([&] { return reloadTransport->starts == 1; })) {
                    return playbackFailure(__LINE__);
                }
                if (mode == audio::ITransport::StartMode::Wait) {
                    reloadService.Prepare(1);
                }
                reloadTransport->stream = stream;
                const auto starts = reloadTransport->starts;
                const auto uri = reloadTransport->uri;
                if (api::ReloadOutput(host.Engine()) != MC_OK ||
                    !host.Await([&] { return reloadTransport->reloads == 1; }) ||
                    reloadTransport->starts != starts + 1 || reloadTransport->uri != uri ||
                    reloadTransport->lastStartMode != mode || reloadService.Queue().CurrentIndex() != 1)
                {
                    std::fprintf(stderr,
                        "startup reload: mode=%d stream=%d reloads=%u starts=%u expected=%u uri_preserved=%d\n",
                        static_cast<int>(mode), static_cast<int>(stream), reloadTransport->reloads,
                        reloadTransport->starts, starts + 1, reloadTransport->uri == uri);
                    return playbackFailure(__LINE__);
                }

                /* an explicit stop retains the queue row but cancels startup intent. */
                if (reloadPlayback.Control(MC_PLAYBACK_STOP) != MC_OK) {
                    return playbackFailure(__LINE__);
                }
                const auto stoppedStarts = reloadTransport->starts;
                if (api::ReloadOutput(host.Engine()) != MC_OK ||
                    !host.Await([&] { return reloadTransport->reloads == 2; }) ||
                    reloadTransport->starts != stoppedStarts ||
                    reloadTransport->state != musik::core::audio::PlaybackState::Stopped)
                {
                    return playbackFailure(__LINE__);
                }
            }
        }

        /* finish startup between the two transport getters. a stale Stopped read must not cause
        the following Playing stream read to discard the requested playback. */
        {
            const auto reloadTransport = std::make_shared<TestTransport>();
            audio::LocalPlaybackService reloadService(host.Queue(), local, reloadTransport);
            host.Dispatch();
            auto reloadPlayback = OpenFixturePlayback(*context.Get(), reloadService);
            reloadTransport->holdStartup = true;
            if (reloadPlayback.Play(result, 1) != MC_OK ||
                !host.Await([&] { return reloadTransport->starts == 1; }) ||
                api::ReloadOutput(host.Engine()) != MC_OK)
            {
                return playbackFailure(__LINE__);
            }
            reloadTransport->completeStartupOnStateRead = true;
            if (!host.Await([&] { return reloadTransport->reloads == 1; }) ||
                reloadTransport->starts != 2 || reloadTransport->uri.empty() ||
                reloadTransport->lastStartMode != audio::ITransport::StartMode::Immediate)
            {
                std::fprintf(stderr, "startup transition reload: starts=%u uri_preserved=%d\n",
                    reloadTransport->starts, !reloadTransport->uri.empty());
                return playbackFailure(__LINE__);
            }
        }

        /* a cancelled scan retains processed database changes. both the initial
        and a newly selected library must invalidate cached queue metadata. */
        for (const bool rebind : { false, true }) {
            const auto cacheTransport = std::make_shared<TestTransport>();
            cacheTransport->Stop();
            audio::LocalPlaybackService cacheService(host.Queue(), local, cacheTransport);
            host.Dispatch();
            auto cachePlayback = OpenFixturePlayback(*context.Get(), cacheService);
            if (rebind) {
                if (cachePlayback.ReplaceQueue(result) != MC_OK || cachePlayback.ClearQueue() != MC_OK) {
                    return playbackFailure(__LINE__);
                }
            }
            if (cachePlayback.Play(result, 0) != MC_OK ||
                !host.Await([&] { return cacheService.Queue().CurrentIndex() == 0; })) {
                return playbackFailure(__LINE__);
            }
            /* release each retained track before checking cache invalidation. */
            const auto readRating = [&]() -> std::optional<int64_t> {
                const auto starts = cacheTransport->starts;
                cacheService.Play(0);
                if (!host.Await([&] { return cacheTransport->starts > starts; })) {
                    return std::nullopt;
                }
                cacheTransport->StreamEvent.Publish(audio::StreamState::Buffered, cacheTransport->Uri(), cacheTransport->activeStreamId);
                host.Dispatch();
                const auto track = cacheService.GetPlaying();
                if (!track) {
                    return std::nullopt;
                }
                return track->Rating().value_or(0);
            };
            const auto original = readRating();
            if (!original || !local->Indexer()) {
                return playbackFailure(__LINE__);
            }
            const auto updated = *original == MC_TRACK_RATING_MAX ? 0 : MC_TRACK_RATING_MAX;
            /* use the public mutation boundary, then publish the scanner terminal
            outcome separately so this proves cancellation invalidation itself. */
            const auto writeRating = [&](uint32_t rating) {
                std::optional<mc_result> status;
                const auto before = query_test_wakeup_count();
                result.Ref(0).SetRating(context, rating,
                    [&](mc_result result, std::string_view) { status = result; });
                return query_test_wait_for_wakeup(before + 1) && context.Dispatch() == MC_OK && status == MC_OK;
            };
            if (!writeRating(updated) || readRating() != original) {
                return playbackFailure(__LINE__);
            }
            publish(MC_INDEXER_CANCELLED);
            const auto refreshed = readRating();
            if (!refreshed || *refreshed != updated) {
                return playbackFailure(__LINE__);
            }
            if (!writeRating(static_cast<uint32_t>(*original))) {
                return playbackFailure(__LINE__);
            }
            publish(MC_INDEXER_FAILED);
            if (readRating() != original) {
                return playbackFailure(__LINE__);
            }
        }

        const auto transport = std::make_shared<TestTransport>();
        std::optional<api::Playback> playback;
        {
            audio::LocalPlaybackService service(host.Queue(), local, transport);
            host.Dispatch();
            playback.emplace(OpenFixturePlayback(*context.Get(), service));
            mc_play_queue* rawQueue = nullptr;
            if (mc_playback_get_queue(playback->Get(), &rawQueue) != MC_OK) return playbackFailure(__LINE__);
            const auto originalRaw = rawQueue;
            const bool preservedOutput = mc_playback_get_queue(playback->Get(), &rawQueue) == MC_ERROR_INVALID_ARGUMENT &&
                rawQueue == originalRaw;
            mc_play_queue_destroy(&rawQueue);
            if (!preservedOutput || rawQueue) return playbackFailure(__LINE__);

            /* Default snapshots, bounds, and every transport-state mapping cross the C surface. */
            if (mc_playback_get_state(playback->Get(), nullptr) != MC_ERROR_INVALID_ARGUMENT) {
                return playbackFailure(__LINE__);
            }
            for (const auto state : {musik::core::audio::PlaybackState::Stopped, musik::core::audio::PlaybackState::Paused,
                musik::core::audio::PlaybackState::Prepared, musik::core::audio::PlaybackState::Playing}) {
                transport->state = state;
                const auto playbackState = playback->State();
                const auto expectedState = state == musik::core::audio::PlaybackState::Stopped ? MC_PLAYBACK_STOPPED :
                    state == musik::core::audio::PlaybackState::Paused ? MC_PLAYBACK_PAUSED :
                    state == musik::core::audio::PlaybackState::Prepared ? MC_PLAYBACK_PREPARED : MC_PLAYBACK_PLAYING;
                if (!playbackState || playbackState->transport_state != expectedState) return playbackFailure(__LINE__);
            }

            if (playback->Control(static_cast<mc_playback_command>(0)) != MC_ERROR_UNSUPPORTED ||
                playback->Control(static_cast<mc_playback_command>(MC_PLAYBACK_RESUME + 1)) != MC_ERROR_UNSUPPORTED ||
                playback->SetVolume(std::numeric_limits<double>::quiet_NaN()) != MC_ERROR_INVALID_ARGUMENT ||
                playback->Seek(std::numeric_limits<double>::infinity()) != MC_ERROR_INVALID_ARGUMENT ||
                playback->Seek(-1) != MC_ERROR_INVALID_ARGUMENT ||
                playback->Control(static_cast<mc_playback_command>(UINT32_MAX)) != MC_ERROR_UNSUPPORTED)
            {
                return playbackFailure(__LINE__);
            }
            const auto empty = playback->Queue();
            if (!empty || empty->Size() || empty->CurrentIndex() != SIZE_MAX ||
                playback->PlayQueueEntry(*empty, 0) != MC_ERROR_NOT_FOUND) return playbackFailure(__LINE__);
            if (playback->Control(MC_PLAYBACK_TOGGLE_PAUSE) != MC_OK ||
                transport->state != musik::core::audio::PlaybackState::Paused ||
                playback->SetVolume(0.25) != MC_OK ||
                transport->volume != 0.25 ||
                playback->SetVolume(1.5) != MC_ERROR_INVALID_ARGUMENT ||
                playback->Control(MC_PLAYBACK_STOP) != MC_OK ||
                transport->state != musik::core::audio::PlaybackState::Stopped) return playbackFailure(__LINE__);

            if (playback->Seek(12) != MC_OK ||
                playback->Control(MC_PLAYBACK_TOGGLE_MUTE) != MC_OK) return playbackFailure(__LINE__);
            const auto playbackState = playback->State();
            if (!playbackState || playbackState->transport_state != MC_PLAYBACK_STOPPED || playbackState->volume != 0.25 ||
                playbackState->position != 12 || playbackState->duration != 30 || !playbackState->muted) return playbackFailure(__LINE__);

            /* A worker sees the same snapshot and queue as the owner. */
            auto reads = std::async(std::launch::async, [&] {
                const auto workerState = playback->State();
                return workerState && workerState->volume == playbackState->volume && playback->Queue().has_value();
            });
            while (reads.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) context.Dispatch();
            if (!reads.get()) return playbackFailure(__LINE__);

            const auto queueHas = [&](std::initializer_list<int64_t> expected) {
                const auto queue = playback->Queue();
                if (!queue) {
                    return false;
                }

                size_t count = 0;
                const auto ids = queue->Ids(count);
                return count == expected.size() && std::equal(expected.begin(), expected.end(), ids);
            };

            if (playback->Play(result, 2) != MC_ERROR_NOT_FOUND ||
                playback->Play(result, 1) != MC_OK ||
                !host.Await([&] { return service.Queue().CurrentIndex() == 1; }) ||
                !queueHas({ result.Id(0), result.Id(1) })) return playbackFailure(__LINE__);
            /* the remote server reads this service when the decoder has no duration. */
            transport->duration = -1;
            if (service.GetDuration() != 1.0) {
                return playbackFailure(__LINE__);
            }
            /* uncached streams can omit a duration even when the library knows it. */
            const auto fallbackState = playback->State();
            if (!fallbackState || fallbackState->duration != 1.0) {
                return playbackFailure(__LINE__);
            }
            transport->StreamEvent.Publish(musik::core::audio::StreamState::Buffered, transport->Uri(), transport->activeStreamId);
            if (!host.Await([&] { return static_cast<bool>(service.GetPlaying()); })) {
                return playbackFailure(__LINE__);
            }
            /* Each new player hydrates its immutable row from the stored text. */
            const std::pair<const char*, double> durations[] = {
                { "", 0 }, { "invalid", 0 }, { "1e9999", 0 }, { "nan", 0 },
                { "-5", 0 }, { "12seconds", 0 }, { "0", 0 }, { "12.5", 12.5 },
            };
            for (const auto& [value, expected] : durations) {
                db::Statement update("UPDATE tracks SET duration=? WHERE id=?", database);
                update.BindText(0, value);
                update.BindInt64(1, result.Id(1));
                if (update.Step() != db::Done) return playbackFailure(__LINE__);
                auto durationTransport = std::make_shared<TestTransport>();
                durationTransport->duration = -1;
                audio::LocalPlaybackService durationService(host.Queue(), local, durationTransport);
                host.Dispatch();
                auto durationPlayback = OpenFixturePlayback(*context.Get(), durationService);
                if (durationPlayback.Play(result, 1) != MC_OK ||
                    !host.Await([&] { return durationService.Queue().CurrentIndex() == 1; }) ||
                    durationService.GetDuration() != expected) {
                    return playbackFailure(__LINE__);
                }
                durationTransport->StreamEvent.Publish(audio::StreamState::Buffered,
                    durationTransport->Uri(), durationTransport->activeStreamId);
                host.Dispatch();
                const auto loaded = durationService.GetPlaying();
                const auto duration = loaded ? loaded->Duration() : std::nullopt;
                const bool valid = expected > 0 || std::string_view(value) == "0";
                if (!loaded || duration.has_value() != valid || (duration && duration->count() != expected))
                {
                    return playbackFailure(__LINE__);
                }
            }
            if (!editFixture("UPDATE tracks SET duration=(SELECT duration FROM saved_track) WHERE id=?")) {
                return playbackFailure(__LINE__);
            }
            transport->duration = 30;
            if (service.GetDuration() != 30.0) {
                return playbackFailure(__LINE__);
            }
            const auto original = playback->Queue();
            if (!original || playback->Move(*original, 1, 0) != MC_OK ||
                !queueHas({ result.Id(1), result.Id(0) }) ||
                playback->Remove(*original, 1) != MC_ERROR_STALE_SNAPSHOT) return playbackFailure(__LINE__);
            const auto reordered = playback->Queue();
            if (!reordered || playback->Remove(*reordered, 1) != MC_OK || service.Queue().Count() != 1 ||
                playback->Remove(*reordered, 1) != MC_ERROR_STALE_SNAPSHOT ||
                playback->ClearQueue() != MC_OK || service.Queue().Count() != 0) return playbackFailure(__LINE__);

            const auto first = result.Ref(0);
            const auto second = result.Ref(1);
            if (playback->UseTrack(first, MC_PLAYBACK_TRACK_PLAY_NOW) != MC_OK ||
                !host.Await([&] { return service.Queue().CurrentIndex() == 0; }) ||
                transport->state != musik::core::audio::PlaybackState::Playing ||
                !queueHas({ first.Id() }) ||
                playback->UseTrack(first, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
                playback->UseTrack(second, MC_PLAYBACK_TRACK_PLAY_NEXT) != MC_OK ||
                !queueHas({ first.Id(), second.Id(), first.Id() }) ||
                playback->UseTrack(second, MC_PLAYBACK_TRACK_PREPEND) != MC_OK ||
                !queueHas({ second.Id(), first.Id(), second.Id(), first.Id() })) return playbackFailure(__LINE__);

            if (playback->UseTrack({}, MC_PLAYBACK_TRACK_APPEND) != MC_ERROR_INVALID_ARGUMENT ||
                playback->UseTrack(first, static_cast<mc_playback_track_action>(0)) != MC_ERROR_UNSUPPORTED) return playbackFailure(__LINE__);

            /* Snapshots preserve duplicate IDs and remain valid across subsequent edits. */
            const auto captured = playback->Queue();
            const std::array expected{ second.Id(), first.Id(), second.Id(), first.Id() };
            const auto sameRevision = playback->Queue();
            if (!captured || !sameRevision || !sameRevision->SameEntries(*captured) ||
                captured->Tracks().Size() != expected.size())
            {
                return playbackFailure(__LINE__);
            }
            /* paging the same queue repeatedly must not recopy its entire ID array. */
            size_t firstCount = 0, secondCount = 0;
            if (captured->Ids(firstCount) != sameRevision->Ids(secondCount)) {
                std::fprintf(stderr, "unchanged local queue recopied its track IDs\n");
                return playbackFailure(__LINE__);
            }
            const auto projection = captured->Tracks();
            const auto captureMatches = [&] {
                if (!captured) return playbackFailure(__LINE__);
                size_t count = 0;
                const auto ids = captured->Ids(count);
                return count == expected.size() && std::equal(expected.begin(), expected.end(), ids) &&
                    projection.Id(0) == expected[0] && projection.Id(2) == expected[2];
            };
            if (!captureMatches() ||
                captured->IsShuffled() || playback->PlayQueueEntry(*captured, 2) != MC_OK ||
                !host.Await([&] { return service.Queue().CurrentIndex() == 2; }) ||
                empty->Size()) return playbackFailure(__LINE__);

            if (playback->Control(MC_PLAYBACK_TOGGLE_SHUFFLE) != MC_OK) return playbackFailure(__LINE__);
            const auto shuffled = playback->Queue();
            if (!shuffled || shuffled->SameEntries(*captured) || !shuffled->IsShuffled() || shuffled->Size() != expected.size()) return playbackFailure(__LINE__);
            size_t shuffledCount = 0;
            const auto shuffledIds = shuffled->Ids(shuffledCount);
            /* the second occurrence of the same track must lead the shuffle and
            return to its original position when shuffle is disabled. */
            if (service.Queue().CurrentIndex() != 0 || shuffledIds[0] != expected[2]) {
                return playbackFailure(__LINE__);
            }
            std::vector<int64_t> sortedActual(shuffledIds, shuffledIds + shuffledCount);
            std::vector<int64_t> sortedExpected(expected.begin(), expected.end());
            std::sort(sortedActual.begin(), sortedActual.end());
            std::sort(sortedExpected.begin(), sortedExpected.end());
            if (sortedActual != sortedExpected || playback->Control(MC_PLAYBACK_TOGGLE_SHUFFLE) != MC_OK) return playbackFailure(__LINE__);
            auto restored = playback->Queue();
            if (service.Queue().CurrentIndex() != 2) {
                return playbackFailure(__LINE__);
            }
            if (!restored || restored->IsShuffled() || playback->PlayQueueEntry(*restored, 2) != MC_OK ||
                !captureMatches()) return playbackFailure(__LINE__);
            size_t restoredCount = 0;
            const auto restoredIds = restored->Ids(restoredCount);
            auto movedQueue = std::move(*restored);
            size_t movedCount = 0;
            if (restored->Size() || movedQueue.Ids(movedCount) != restoredIds ||
                movedCount != expected.size() || !std::equal(expected.begin(), expected.end(), restoredIds)) return playbackFailure(__LINE__);

            /* swap duplicate occurrences through validated edits; the final IDs are unchanged. */
            auto edit = playback->Queue();
            if (!edit || playback->Move(*edit, 0, 2) != MC_OK) return playbackFailure(__LINE__);
            edit = playback->Queue();
            if (!edit || playback->Move(*edit, 1, 0) != MC_OK) return playbackFailure(__LINE__);
            edit = playback->Queue();
            if (!edit || playback->Remove(*edit, expected.size()) != MC_ERROR_NOT_FOUND) return playbackFailure(__LINE__);
            if (playback->PlayQueueEntry(*captured, 0) != MC_ERROR_STALE_SNAPSHOT ||
                playback->Move(*captured, 0, 1) != MC_ERROR_STALE_SNAPSHOT ||
                playback->Remove(*captured, 0) != MC_ERROR_STALE_SNAPSHOT ||
                service.Queue().Count() != expected.size() || service.Queue().CurrentIndex() != 0) return playbackFailure(__LINE__);
            const auto current = playback->Queue();
            if (!current || playback->PlayQueueEntry(*current, 2) != MC_OK) return playbackFailure(__LINE__);

            /* Each edit sees the current occurrence, even before the dispatcher drains. */
            if (playback->UseTrack(first, MC_PLAYBACK_TRACK_PREPEND) != MC_OK ||
                playback->UseTrack(first, MC_PLAYBACK_TRACK_PREPEND) != MC_OK ||
                service.Queue().CurrentIndex() != 4) return playbackFailure(__LINE__);
            auto crossingMove = playback->Queue();
            if (!crossingMove || playback->Move(*crossingMove, 0, 5) != MC_OK ||
                service.Queue().CurrentIndex() != 3) return playbackFailure(__LINE__);
            crossingMove = playback->Queue();
            if (!crossingMove || playback->Move(*crossingMove, 5, 0) != MC_OK ||
                service.Queue().CurrentIndex() != 4) return playbackFailure(__LINE__);
            if (playback->Control(MC_PLAYBACK_TOGGLE_SHUFFLE) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            host.Dispatch();
            host.Dispatch();
            /* replacing a shuffled queue turns shuffle off. listeners must
            see that mode change even when no playback command follows. */
            unsigned changes = 0;
            auto modes = playback->RegisterListener([&](const mc_playback_event&) {
                ++changes;
            }, { MC_PLAYBACK_CHANGED_MODE });
            if (playback->ReplaceQueue(projection) != MC_OK || service.Queue().IsShuffled() ||
                service.Queue().Count() != expected.size()) {
                return playbackFailure(__LINE__);
            }
            host.Dispatch();
            host.Dispatch();
            if (changes != 1) {
                return playbackFailure(__LINE__);
            }
            modes.UnregisterListener();

            service.Stop();
            service.ClearQueue();
            const auto unavailable = playback->Queue();
            const bool rejected = unavailable && !unavailable->Size() &&
                playback->PlayQueueEntry(*current, 0) == MC_ERROR_STALE_SNAPSHOT &&
                playback->Remove(*current, 0) == MC_ERROR_STALE_SNAPSHOT &&
                service.Queue().Count() == 0;
            if (!rejected || !captureMatches() ||
                playback->UseTrack(first, MC_PLAYBACK_TRACK_APPEND) != MC_OK ||
                service.Queue().LibraryAt(0)->Service() != local || playback->ClearQueue() != MC_OK)
            {
                return playbackFailure(__LINE__);
            }

            /* removing another listener before its turn skips that queued notification.
            the new listener starts with the next queue change. */
            host.Dispatch();
            unsigned firstCalls = 0;
            unsigned cancelledCalls = 0;
            unsigned replacementCalls = 0;
            api::Listener firstListener;
            api::Listener secondListener;
            /* a throwing listener must not prevent delivery to the other listeners. */
            auto throwing = playback->RegisterQueueListener([](const mc_play_queue_event&) {
                throw std::runtime_error("test listener failure");
            });
            firstListener = playback->RegisterQueueListener([&](const mc_play_queue_event& event) {
                if (event.type == MC_PLAY_QUEUE_CHANGED && event.struct_size == sizeof(event)) {
                    ++firstCalls;
                }
                secondListener = playback->RegisterQueueListener([&](const mc_play_queue_event&) { ++replacementCalls; });
                firstListener.UnregisterListener();
            });
            secondListener = playback->RegisterQueueListener([&](const mc_play_queue_event&) { ++cancelledCalls; });
            if (playback->ClearQueue() != MC_OK || playback->ClearQueue() != MC_OK) return playbackFailure(__LINE__);
            host.Dispatch();
            if (firstCalls || cancelledCalls) return playbackFailure(__LINE__);
            host.Dispatch();
            throwing.UnregisterListener();
            if (firstCalls != 1 || cancelledCalls || replacementCalls ||
                playback->ClearQueue() != MC_OK) return playbackFailure(__LINE__);
            host.Dispatch();
            host.Dispatch();
            if (replacementCalls != 1 || playback->ClearQueue() != MC_OK) return playbackFailure(__LINE__);
            host.Dispatch();
            secondListener.UnregisterListener();
            host.Dispatch();
            if (replacementCalls != 1) return playbackFailure(__LINE__);

            /* Load through the typed playlist query with playback stopped. */
            const std::vector savedIds{ second.Id(), first.Id(), second.Id(), first.Id(), first.Id() };
            constexpr auto playlistName = "Queue Load Fixture";
            auto wake = query_test_wakeup_count();
            int64_t playlistId = 0;
            source->SavePlaylistByIds(context, 0, playlistName, { first.Id() },
                [&](mc_result status, int64_t id, std::string_view) { if (status == MC_OK) playlistId = id; });
            if (!query_test_wait_for_wakeup(wake + 1) || context.Dispatch() != MC_OK || playlistId <= 0) return playbackFailure(__LINE__);

            wake = query_test_wakeup_count();
            bool listed = false;
            source->ListPlaylists(context, [&](mc_result status, auto entries, std::string_view) {
                listed = status == MC_OK && std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
                    return entry.id == playlistId && entry.name == playlistName;
                });
            });
            if (!query_test_wait_for_wakeup(wake + 1) || context.Dispatch() != MC_OK || !listed) return playbackFailure(__LINE__);

            wake = query_test_wakeup_count();
            bool overwritten = false;
            source->SavePlaylistByIds(context, playlistId, {}, { second.Id(), first.Id(), second.Id() },
                [&](mc_result status, int64_t id, std::string_view) { overwritten = status == MC_OK && id == playlistId; });
            if (!query_test_wait_for_wakeup(wake + 1) || context.Dispatch() != MC_OK || !overwritten) return playbackFailure(__LINE__);

            wake = query_test_wakeup_count();
            bool appended = false;
            source->AppendPlaylistByIds(context, playlistId, { first.Id(), first.Id() },
                [&](mc_result status, int64_t id, std::string_view) { appended = status == MC_OK && id == playlistId; });
            if (!query_test_wait_for_wakeup(wake + 1) || context.Dispatch() != MC_OK || !appended) return playbackFailure(__LINE__);

            mc_result loaded = MC_ERROR_INTERNAL;
            const auto load = [&](mc_result status, api::TrackList tracks, std::string_view) {
                loaded = status == MC_OK ? playback->ReplaceQueue(tracks) : status;
            };
            wake = query_test_wakeup_count();
            source->OpenPlaylist(context, playlistId, load);
            if (!query_test_wait_for_wakeup(wake + 1) || context.Dispatch() != MC_OK || loaded != MC_OK ||
                transport->state != musik::core::audio::PlaybackState::Stopped) return playbackFailure(__LINE__);
            const auto loadedQueue = playback->Queue();
            size_t loadedCount = 0;
            const auto ids = loadedQueue ? loadedQueue->Ids(loadedCount) : nullptr;
            if (loadedCount != savedIds.size() || !std::equal(savedIds.begin(), savedIds.end(), ids)) return playbackFailure(__LINE__);

            /* Stop retains the row for selection and Play Next, without a playing highlight. */
            if (playback->PlayQueueEntry(*loadedQueue, 0) != MC_OK ||
                !host.Await([&] { return service.Queue().CurrentIndex() == 0; }) ||
                playback->Control(MC_PLAYBACK_STOP) != MC_OK) return playbackFailure(__LINE__);
            const auto stopped = playback->Queue();
            if (!stopped || stopped->RetainedIndex() != 0 || stopped->CurrentIndex() != SIZE_MAX ||
                playback->UseTrack(second, MC_PLAYBACK_TRACK_PLAY_NEXT) != MC_OK) return playbackFailure(__LINE__);
            const auto afterPlayNext = playback->Queue();
            size_t afterPlayNextCount = 0;
            const auto afterPlayNextIds = afterPlayNext ? afterPlayNext->Ids(afterPlayNextCount) : nullptr;
            if (afterPlayNextCount < 3 || afterPlayNextIds[1] != second.Id() ||
                afterPlayNextIds[2] != first.Id()) return playbackFailure(__LINE__);

            /* clear the previous source before dispatching the ready result. */
            wake = query_test_wakeup_count();
            source->OpenPlaylist(context, playlistId, load);
            if (!query_test_wait_for_wakeup(wake + 1)) return playbackFailure(__LINE__);
            service.Stop();
            service.ClearQueue();
            const bool adopted = context.Dispatch() == MC_OK && loaded == MC_OK &&
                service.Queue().LibraryAt(0)->Service() == local;
            if (!adopted || playback->Play(result, 0) != MC_OK || playback->UseTrack(second, MC_PLAYBACK_TRACK_APPEND) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            const auto preservedQueueSize = service.Queue().Count();

            /* Rename and delete the selected playlist, leaving the active queue alone. */
            constexpr auto renamedName = "Renamed Queue Fixture";
            mc_result mutation = MC_ERROR_INTERNAL;
            const auto mutated = [&](mc_result status, int64_t id, std::string_view) {
                mutation = id == playlistId ? status : MC_ERROR_NOT_FOUND;
            };
            source->RenamePlaylist(context, playlistId, renamedName, mutated);
            if (!query_test_dispatch_until(context.Get(), [&] { return mutation != MC_ERROR_INTERNAL; }) || mutation != MC_OK) return playbackFailure(__LINE__);
            listed = false;
            source->ListPlaylists(context, [&](mc_result status, auto entries, std::string_view) {
                listed = status == MC_OK && std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
                    return entry.id == playlistId && entry.name == renamedName;
                });
            });
            if (!query_test_dispatch_until(context.Get(), [&] { return listed; })) return playbackFailure(__LINE__);
            mutation = MC_ERROR_INTERNAL;
            source->DeletePlaylist(context, playlistId, mutated);
            if (!query_test_dispatch_until(context.Get(), [&] { return mutation != MC_ERROR_INTERNAL; }) || mutation != MC_OK ||
                service.Queue().Count() != preservedQueueSize) return playbackFailure(__LINE__);
            bool removed = false;
            source->ListPlaylists(context, [&](mc_result status, auto entries, std::string_view) {
                removed = status == MC_OK && std::none_of(entries.begin(), entries.end(),
                    [&](const auto& entry) { return entry.id == playlistId; });
            });
            if (!query_test_dispatch_until(context.Get(), [&] { return removed; })) return playbackFailure(__LINE__);

            mc_result otherThread = MC_OK;
            auto otherHandle = OpenFixturePlayback(*context.Get(), service);
            mc_result otherOpen = MC_OK;
            auto caller = std::async(std::launch::async, [&] {
                mc_playback* offThread = nullptr;
                otherOpen = mc_playback::Open(*context.Get(), service, &offThread);
                mc_playback_destroy(&offThread);
                otherThread = otherHandle.Control(MC_PLAYBACK_STOP);
            });
            while (caller.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) context.Dispatch();
            caller.get();
            if (otherOpen != MC_OK || otherThread != MC_OK ||
                otherHandle.Control(MC_PLAYBACK_STOP) != MC_OK)
            {
                return playbackFailure(__LINE__);
            }

            /* reloading a remote must release its worker before joining it, even
            when the host has not yet dispatched the worker's command. */
            std::stop_source stop;
            mc_playback* pluginHandle = nullptr;
            if (mc_playback::Open(*context.Get(), service, &pluginHandle, stop.get_token()) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            api::Playback pinned(pluginHandle);
            const auto pendingWake = query_test_wakeup_count();
            auto pending = std::async(std::launch::async, [&] { return pinned.SetVolume(0.03125); });
            const bool admitted = query_test_wait_for_wakeup(pendingWake + 1);
            stop.request_stop();
            const bool released = pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            context.Dispatch();
            if (!admitted || !released || pending.get() != MC_ERROR_CANCELLED || transport->volume == 0.03125) {
                return playbackFailure(__LINE__);
            }

            /* A fresh service has no queued edit events from earlier scenarios. */
            const auto stateTransport = std::make_shared<TestTransport>();
            audio::LocalPlaybackService stateService(host.Queue(), local, stateTransport);
            host.Dispatch();
            {
                auto destinationQueue = std::make_shared<runtime::MessageQueue>();
                auto destination = std::make_shared<audio::PlaybackDestination>(destinationQueue, &stateService);
                unsigned deliveries = 0;
                auto observer = destination->Events()->Subscribe([](void* data, const mc_playback_event* notification) {
                    if (notification->type == MC_PLAYBACK_CHANGED_VOLUME) ++*static_cast<unsigned*>(data);
                }, &deliveries);
                const auto engineEvents = stateService.Events().lock();
                engineEvents->Notify(MC_PLAYBACK_CHANGED_VOLUME);
                engineEvents->Notify(MC_PLAYBACK_CHANGED_VOLUME);
                if (deliveries) return playbackFailure(__LINE__);
                host.Dispatch();
                if (deliveries != 1) return playbackFailure(__LINE__);
                destinationQueue->Dispatch();
                if (deliveries != 1) return playbackFailure(__LINE__);
            }
            auto statePlayback = OpenFixturePlayback(*context.Get(), stateService);
            struct LiveEvents {
                std::vector<mc_playback_event_type> received;
            } live;
            const auto record = [](void* data, const mc_playback_event* notification) {
                auto& events = *static_cast<LiveEvents*>(data);
                events.received.push_back(notification->type);
            };
            mc_result subscribed = MC_ERROR_INTERNAL;
            mc_subscription* listener = nullptr;
            std::thread subscribe([&] {
                subscribed = mc_playback_register_listener(statePlayback.Get(), record, &live, nullptr, 0, &listener);
            });
            subscribe.join();
            if (subscribed != MC_OK) {
                return playbackFailure(__LINE__);
            }
            mc_subscription* invalid = nullptr;
            constexpr auto invalidEvent = static_cast<mc_playback_event_type>(0);
            if (mc_playback_register_listener(statePlayback.Get(), record, &live, nullptr, 1, &invalid) !=
                    MC_ERROR_INVALID_ARGUMENT ||
                mc_playback_register_listener(statePlayback.Get(), record, &live, &invalidEvent, 1, &invalid) !=
                    MC_ERROR_INVALID_ARGUMENT)
            {
                return playbackFailure(__LINE__);
            }

            LiveEvents scoped;
            const auto owner = std::this_thread::get_id();
            bool deliveredOnOwner = true;
            api::PlaybackEventSubscription subscriber(OpenFixturePlayback(*context.Get(), stateService),
                [&](const mc_playback_event& notification) {
                    deliveredOnOwner &= std::this_thread::get_id() == owner;
                    scoped.received.push_back(notification.type);
                });
            LiveEvents filtered;
            std::vector filter { MC_PLAYBACK_CHANGED_TRACK, MC_PLAYBACK_CHANGED_VOLUME };
            api::PlaybackEventSubscription filteredSubscriber(OpenFixturePlayback(*context.Get(), stateService),
                [&](const mc_playback_event& notification) { filtered.received.push_back(notification.type); }, filter);
            std::fill(filter.begin(), filter.end(), MC_PLAYBACK_CHANGED_MODE);

            unsigned destroyedCalls = 0;
            auto destroyed = std::make_unique<api::PlaybackEventSubscription>(OpenFixturePlayback(*context.Get(), stateService),
                [&](const mc_playback_event&) { ++destroyedCalls; });

            /* Seed the values the engine will capture, then restore the library after hydration. */
            constexpr auto playbackTitle = "$Playback metadata";
            if (!editFixture("UPDATE tracks SET title='$Playback metadata', external_id='playing-external-id', disc=2, track=NULL WHERE id=?") ||
                !editFixture("UPDATE albums SET name='' WHERE id=(SELECT album_id FROM saved_track WHERE id=?)") ||
                !editFixture("UPDATE genres SET name='Playback genre' WHERE id=(SELECT genre_id FROM saved_track WHERE id=?)") ||
                !editFixture("DELETE FROM replay_gain WHERE track_id=?") ||
                !editFixture("INSERT INTO replay_gain(track_id,track_gain,track_peak) VALUES(?,1.0,1.0)"))
            {
                return playbackFailure(__LINE__);
            }
            const auto previousGain = api::ReadPlaybackGainSettings();
            if (api::SetReplayGain(MC_REPLAY_GAIN_TRACK) != MC_OK || statePlayback.Play(result, 1) != MC_OK ||
                !host.Await([&] { return stateService.Queue().CurrentIndex() == 1; }) ||
                api::SetReplayGain(previousGain.replay_gain) != MC_OK || !stateTransport->lastGain.peakValid ||
                stateTransport->lastGain.peak != 1.0f || std::abs(stateTransport->lastGain.gain - 1.122018f) > 0.00001f)
            {
                return playbackFailure(__LINE__);
            }
            stateTransport->state = musik::core::audio::PlaybackState::Prepared;
            stateTransport->PlaybackEvent.Publish(musik::core::audio::PlaybackState::Prepared, stateTransport->activeStreamId);
            stateTransport->stream = musik::core::audio::StreamState::Buffered;
            stateTransport->StreamEvent.Publish(musik::core::audio::StreamState::Buffered, stateTransport->Uri(), stateTransport->activeStreamId);
            stateTransport->VolumeChanged.Publish();
            stateTransport->VolumeChanged.Publish();
            stateTransport->TimeChanged.Publish(0);
            stateService.SetRepeatMode(musik::core::audio::RepeatMode::Track);

            /* Deliver each distinct event once, with the registration filter copied at subscribe time. */
            host.Dispatch();
            if (!live.received.empty() || !scoped.received.empty() || !filtered.received.empty() || destroyedCalls) {
                return playbackFailure(__LINE__);
            }
            std::thread destroy([subscription = std::move(destroyed)]() mutable { subscription.reset(); });
            destroy.join();
            host.Dispatch();
            const std::vector allEvents {
                MC_PLAYBACK_CHANGED_TRACK, MC_PLAYBACK_CHANGED_STATE, MC_PLAYBACK_CHANGED_STREAM,
                MC_PLAYBACK_CHANGED_VOLUME, MC_PLAYBACK_CHANGED_POSITION, MC_PLAYBACK_CHANGED_MODE
            };
            const std::vector filteredEvents { MC_PLAYBACK_CHANGED_TRACK, MC_PLAYBACK_CHANGED_VOLUME };
            const auto liveState = statePlayback.State();
            if (live.received != allEvents || scoped.received != allEvents || destroyedCalls ||
                filtered.received != filteredEvents ||
                !liveState || liveState->stream != MC_PLAYBACK_STREAM_BUFFERED ||
                liveState->repeat != MC_PLAYBACK_REPEAT_TRACK)
            {
                return playbackFailure(__LINE__);
            }

            /* Replace a queued callback from another thread and drop its delivery. */
            stateTransport->VolumeChanged.Publish();
            host.Dispatch();
            LiveEvents replacement;
            std::thread replace([&] {
                mc_unregister_listener(&listener);
                subscribed = mc_playback_register_listener(statePlayback.Get(), record, &replacement, nullptr, 0, &listener);
            });
            replace.join();
            host.Dispatch();
            if (subscribed != MC_OK || live.received != allEvents || !replacement.received.empty() ||
                scoped.received.size() != allEvents.size() + 1)
            {
                return playbackFailure(__LINE__);
            }

            std::unique_ptr<api::PlaybackEventSubscription> self;
            size_t selfCalls = 0;
            self = std::make_unique<api::PlaybackEventSubscription>(OpenFixturePlayback(*context.Get(), stateService),
                [&](const mc_playback_event&) {
                    self.reset();
                    ++selfCalls;
                });
            stateTransport->VolumeChanged.Publish();
            stateTransport->TimeChanged.Publish(0);
            host.Dispatch();
            host.Dispatch();
            const std::vector selfBatch { MC_PLAYBACK_CHANGED_VOLUME, MC_PLAYBACK_CHANGED_POSITION };
            if (self || selfCalls != 1 || replacement.received != selfBatch ||
                scoped.received.size() != allEvents.size() + 3)
            {
                return playbackFailure(__LINE__);
            }

            /* A worker can unsubscribe while delivery is in progress. It must wait for the callback. */
            struct InFlight {
                std::mutex mutex;
                std::condition_variable changed;
                bool entered = false;
                bool attempting = false;
                bool returned = false;
                bool callbackFinished = false;
                size_t calls = 0;
            } inFlight;
            const auto block = [](void* data, const mc_playback_event*) {
                auto& state = *static_cast<InFlight*>(data);
                std::unique_lock lock(state.mutex);
                ++state.calls;
                state.entered = true;
                state.changed.notify_one();
                if (!state.changed.wait_for(lock, std::chrono::seconds(2), [&] { return state.attempting; })) {
                    return;
                }
                state.callbackFinished = true;
            };
            mc_unregister_listener(&listener);
            if (mc_playback_register_listener(statePlayback.Get(), block, &inFlight, nullptr, 0, &listener) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            stateTransport->VolumeChanged.Publish();
            host.Dispatch();
            std::thread unsubscribe([&] {
                {
                    std::unique_lock lock(inFlight.mutex);
                    if (!inFlight.changed.wait_for(lock, std::chrono::seconds(2), [&] { return inFlight.entered; })) {
                        return;
                    }
                    inFlight.attempting = true;
                    inFlight.changed.notify_one();
                }
                mc_unregister_listener(&listener);
                {
                    std::lock_guard lock(inFlight.mutex);
                    inFlight.returned = inFlight.callbackFinished;
                    inFlight.changed.notify_one();
                }
            });
            host.Dispatch();
            unsubscribe.join();
            stateTransport->VolumeChanged.Publish();
            host.Dispatch();
            host.Dispatch();
            if (subscribed != MC_OK || !inFlight.returned ||
                inFlight.calls != 1 || scoped.received.size() != allEvents.size() + 5 ||
                selfCalls != 1 || !deliveredOnOwner)
            {
                return playbackFailure(__LINE__);
            }

            for (const auto state : {musik::core::audio::PlaybackState::Paused, musik::core::audio::PlaybackState::Prepared, musik::core::audio::PlaybackState::Playing}) {
                stateTransport->state = state;
                const auto stateQueue = statePlayback.Queue();
                const auto current = statePlayback.CurrentTrack();
                if (!stateQueue || stateQueue->CurrentIndex() != 1 || stateQueue->RetainedIndex() != 1 ||
                    !current || current->Id() != result.Id(1))
                {
                    return playbackFailure(__LINE__);
                }
            }
            const auto retainedTrack = statePlayback.CurrentTrack();
            if (!editFixture("UPDATE tracks SET (title,external_id,disc,track)=(SELECT title,external_id,disc,track FROM saved_track) WHERE id=?") ||
                !editFixture("UPDATE albums SET name=(SELECT album FROM saved_track) WHERE id=(SELECT album_id FROM saved_track WHERE id=?)") ||
                !editFixture("UPDATE genres SET name=(SELECT genre FROM saved_track) WHERE id=(SELECT genre_id FROM saved_track WHERE id=?)") ||
                !editFixture("DELETE FROM replay_gain WHERE track_id=?") ||
                !editFixture("INSERT INTO replay_gain SELECT * FROM saved_gain WHERE track_id=?"))
            {
                return playbackFailure(__LINE__);
            }
            stateTransport->state = musik::core::audio::PlaybackState::Stopped;
            stateTransport->stream = musik::core::audio::StreamState::Buffered;
            const auto metadata = statePlayback.CurrentTrackMetadata();
            if (!metadata || metadata->Id() != result.Id(1) ||
                metadata->Title() != playbackTitle || !metadata->Album().empty() || !metadata->Album().data() ||
                metadata->Value(MC_TRACK_FIELD_TRACK).data() || metadata->Genre() != "Playback genre" ||
                metadata->Value(MC_TRACK_FIELD_EXTERNAL_ID) != "playing-external-id" ||
                metadata->DiscNumber() != 2 || !metadata->ReplayGain() ||
                !metadata->ReplayGain()->track_gain.present || metadata->ReplayGain()->track_gain.value != 1.0f ||
                !metadata->ReplayGain()->track_peak.present || metadata->ReplayGain()->track_peak.value != 1.0f ||
                metadata->ReplayGain()->album_peak.present)
            {
                return playbackFailure(__LINE__);
            }
            stateTransport->state = musik::core::audio::PlaybackState::Playing;

            const auto gainState = statePlayback.State();
            if (!gainState || !gainState->has_replay_gain) {
                return playbackFailure(__LINE__);
            }
            if (!retainedTrack || statePlayback.Control(MC_PLAYBACK_STOP) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            const auto stoppedBeforeNotification = statePlayback.Queue();
            if (!stoppedBeforeNotification || stoppedBeforeNotification->CurrentIndex() != SIZE_MAX ||
                stoppedBeforeNotification->RetainedIndex() != 1 || !stateService.GetPlaying() ||
                statePlayback.CurrentTrack() || statePlayback.CurrentTrackMetadata() ||
                metadata->Title() != playbackTitle)
            {
                return playbackFailure(__LINE__);
            }
            const auto trackWake = query_test_wakeup_count();
            bool readCurrent = false;
            retainedTrack->Read(context, { MC_TRACK_FIELD_ALBUM_ID, MC_TRACK_FIELD_TITLE },
                [&](mc_result status, api::TrackPage page, std::string_view) {
                    readCurrent = status == MC_OK && page.Size() == 1 && page.Id(0) == retainedTrack->Id() &&
                        !page.Value(0, 0).empty() && page.Value(0, 1) == "Evening Flight";
                });
            if (!query_test_wait_for_wakeup(trackWake + 1) || context.Dispatch() != MC_OK || !readCurrent) {
                return playbackFailure(__LINE__);
            }
            if (api::ReloadOutput(host.Engine()) != MC_OK ||
                !host.Await([&] { return stateTransport->reloads == 1; }))
            {
                return playbackFailure(__LINE__);
            }

            /* Cancel an immediate start before the transport ever enters Playing. */
            stateTransport->PlaybackEvent.Publish(musik::core::audio::PlaybackState::Stopped, stateTransport->activeStreamId);
            host.Dispatch();
            host.Dispatch();
            unsigned trackChanges = 0;
            const mc_playback_event_type trackEvent = MC_PLAYBACK_CHANGED_TRACK;
            if (mc_playback_register_listener(statePlayback.Get(), [](void* data, const mc_playback_event*) {
                ++*static_cast<unsigned*>(data);
            }, &trackChanges, &trackEvent, 1, &listener) != MC_OK || statePlayback.Play(result, 1) != MC_OK ||
                !host.Await([&] { return stateService.Queue().CurrentIndex() == 1; }))
            {
                return playbackFailure(__LINE__);
            }

            stateTransport->state = musik::core::audio::PlaybackState::Stopped;
            for (const auto stream : { musik::core::audio::StreamState::Buffering, musik::core::audio::StreamState::Buffered }) {
                stateTransport->stream = stream;
                stateTransport->StreamEvent.Publish(stream, stateTransport->Uri(), stateTransport->activeStreamId);
                host.Dispatch();
                host.Dispatch();
                if (trackChanges != 1 || !statePlayback.CurrentTrack()) {
                    return playbackFailure(__LINE__);
                }
            }

            if (statePlayback.Control(MC_PLAYBACK_STOP) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            stateTransport->StreamEvent.Publish(musik::core::audio::StreamState::Stopped, stateTransport->Uri(), stateTransport->activeStreamId);
            host.Dispatch();
            host.Dispatch();
            if (trackChanges != 2 || statePlayback.CurrentTrack() || stateService.GetPlaying()) {
                return playbackFailure(__LINE__);
            }

            /* closing the session drops a notification already queued for a surviving SDK handle. */
            mc_unregister_listener(&listener);
            unsigned positionChanges = 0;
            const mc_playback_event_type positionEvent = MC_PLAYBACK_CHANGED_POSITION;
            if (mc_playback_register_listener(statePlayback.Get(), [](void* data, const mc_playback_event*) {
                ++*static_cast<unsigned*>(data);
            }, &positionChanges, &positionEvent, 1, &listener) != MC_OK) {
                return playbackFailure(__LINE__);
            }
            stateService.SetTimeChangeMode(audio::TimeChangeMode::Seek);
            stateService.SetPosition(1.0);
            stateService.Shutdown();
            host.Dispatch();
            if (positionChanges != 0 || statePlayback.Control(MC_PLAYBACK_STOP) != MC_ERROR_NOT_FOUND) {
                return playbackFailure(__LINE__);
            }
            mc_unregister_listener(&listener);
        }
        /* shutdown drains accepted worker calls before it tears down services. */
        const auto output = std::make_shared<TestTransport>();
        audio::LocalPlaybackService service(host.Queue(), local, output);
        auto finalHandle = OpenFixturePlayback(*context.Get(), service);
        context.Dispatch();
        const auto finalWake = query_test_wakeup_count();
        auto finalCall = std::async(std::launch::async, [&] { return finalHandle.SetVolume(0.375); });
        const bool queued = query_test_wait_for_wakeup(finalWake + 1);
        const auto closed = context.Close();
        if (!queued || closed != MC_OK || finalCall.get() != MC_OK || output->volume != 0.375) {
            return playbackFailure(__LINE__);
        }
        mc_subscription* late = nullptr;
        return playback->Control(MC_PLAYBACK_STOP) == MC_ERROR_NOT_FOUND &&
            mc_playback_register_listener(playback->Get(), [](void*, const mc_playback_event*) {}, nullptr, nullptr, 0, &late) == MC_ERROR_NOT_FOUND &&
            !playback->State() && !playback->Queue() && !playback->CurrentTrack();
    }
}
