#include <musikcore/visualizer.h>
#include "CoreRuntime.h"
#include "ApiHost.h"
#include "FatalScope.h"
#include "PcmCapture.h"

#include <musikcore/audio/CrossfadeTransport.h>
#include <musikcore/audio/GaplessTransport.h>
#include <musikcore/audio/Outputs.h>
#include <musikcore/audio/PlaybackWorkers.h>
#include <musikcore/audio/Stream.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/output.hpp>
#include <musikcore/settings.hpp>
#include <musikcore/player.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <latch>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <dlfcn.h>
#include <sys/resource.h>
#endif

namespace {
    using namespace musik::core;
    using namespace musik::core::audio;
    using namespace playback_fixture;
    using Clock = std::chrono::steady_clock;

    void* openModule(const std::filesystem::path& path) {
#ifdef _WIN32
        return LoadLibraryW(path.c_str());
#else
        return dlopen(path.c_str(), RTLD_NOW);
#endif
    }

    void closeModule(void* module) {
#ifdef _WIN32
        FreeLibrary(static_cast<HMODULE>(module));
#else
        dlclose(module);
#endif
    }

    template<class Function>
    Function moduleSymbol(void* module, const char* name) {
#ifdef _WIN32
        return reinterpret_cast<Function>(GetProcAddress(static_cast<HMODULE>(module), name));
#else
        return reinterpret_cast<Function>(dlsym(module, name));
#endif
    }

    constexpr int16_t signalLevel = 16384;
    constexpr int pcmScale = 32768;
    constexpr float sampleTolerance = 0.0001f;
    constexpr std::size_t gaplessFirst = 2 * sampleRate + 137;
    constexpr std::size_t gaplessSecond = 2 * sampleRate + 239;
    constexpr std::size_t crossfadeLength = 8 * sampleRate;

    using StereoFrame = std::array<int16_t, 2>;

    StereoFrame ramp(std::size_t frame) {
        /* Nonzero samples identify extra silence and repeated or dropped frames. */
        return {
            static_cast<int16_t>(1000 + (frame * 23) % 13007),
            static_cast<int16_t>(-2000 - static_cast<int>((frame * 71) % 17011))
        };
    }

    void writeWord(std::ostream& stream, uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            stream.put(static_cast<char>(value >> (8 * i)));
        }
    }

    template<class Samples>
    bool writeWave(const std::filesystem::path& path, std::size_t frames, Samples sampleAt) {
        constexpr auto channels = std::tuple_size_v<decltype(sampleAt(0))>;
        constexpr int frameBytes = channels * sizeof(int16_t);
        const auto dataSize = static_cast<uint32_t>(frames * frameBytes);

        std::ofstream stream(path, std::ios::binary);
        stream.write("RIFF", 4);
        writeWord(stream, 36 + dataSize, 4);
        stream.write("WAVEfmt ", 8);
        writeWord(stream, 16, 4);
        writeWord(stream, 1, 2);
        writeWord(stream, channels, 2);
        writeWord(stream, sampleRate, 4);
        writeWord(stream, sampleRate * frameBytes, 4);
        writeWord(stream, frameBytes, 2);
        writeWord(stream, 16, 2);
        stream.write("data", 4);
        writeWord(stream, dataSize, 4);
        for (std::size_t i = 0; i < frames; ++i) {
            for (const auto sample : sampleAt(i)) {
                writeWord(stream, static_cast<uint16_t>(sample), 2);
            }
        }
        stream.close();
        return static_cast<bool>(stream);
    }

    /* the polarity change marks the end of the replacement passage. it comes
    after the HTTP fixture's gated refill so the continuity check spans it. */
    constexpr auto replacementPassageFrames = crossfadeLength / 2;

    bool replacementMarker(const CapturedFrame& frame) {
        return frame.right < -0.05f;
    }

    bool outgoingSignal(const CapturedFrame& frame) {
        return frame.left > 0.05f;
    }

    bool overlapSignal(const CapturedFrame& frame) {
        return frame.left > 0.01f && frame.right > 0.01f;
    }

    bool incomingFullGain(const CapturedFrame& frame) {
        return frame.right > 0.475f && std::abs(frame.left) < sampleTolerance;
    }

    /* release queued audio only after the transport has handled decoder readiness. */
    class BufferedCrossfadeTransport final : public CrossfadeTransport {
    public:
        BufferedCrossfadeTransport(const std::filesystem::path& next, SetCaptureWindow window, FramePredicate holdAt)
        : next(next.string()), window(window), holdAt(holdAt) {}

        ~BufferedCrossfadeTransport() override { this->Destroy(); }

    protected:
        void OnPlayerBuffered(Player* player) override {
            CrossfadeTransport::OnPlayerBuffered(player);
            if (this->window && player->GetUrl() == this->next) {
                this->window(2, this->holdAt);
            }
        }

    private:
        const std::string next;
        const SetCaptureWindow window;
        const FramePredicate holdAt;
    };

    bool prepareMedia(const std::filesystem::path& first, const std::filesystem::path& second,
        bool crossfade, bool markReplacement)
    {
        if (crossfade) {
            return writeWave(first, crossfadeLength, [](auto) { return StereoFrame { signalLevel, 0 }; }) &&
                writeWave(second, crossfadeLength, [markReplacement](auto frame) {
                    const int16_t level = markReplacement && frame >= replacementPassageFrames ? -signalLevel : signalLevel;
                    return StereoFrame { 0, level };
                });
        }

        return writeWave(first, gaplessFirst, ramp) &&
            writeWave(second, gaplessSecond, [](auto i) { return ramp(i + gaplessFirst); });
    }

    template<typename NextPrepared>
    bool play(ITransport& transport, const std::filesystem::path& first, const std::filesystem::path& second,
        ReadCapture read, NextPrepared nextPrepared)
    {
        std::mutex mutex;
        std::condition_variable changed;
        bool playing = false, stopped = false;
        StreamId stoppedStream;
        std::vector<std::pair<std::string, StreamId>> events;
        std::vector<StreamId> streamStarts;
        auto stream = transport.StreamEvent.Subscribe([&](StreamState state, const std::string& uri, StreamId streamId) {
            std::lock_guard lock(mutex);
            events.emplace_back(uri, streamId);
            if (state == StreamState::Playing) {
                streamStarts.push_back(streamId);
            }
        });
        auto connection = transport.PlaybackEvent.Subscribe([&](PlaybackState state, StreamId streamId) {
            std::lock_guard lock(mutex);
            playing |= state == PlaybackState::Playing;
            if (playing && state == PlaybackState::Stopped) {
                stopped = true;
                stoppedStream = streamId;
            }
            changed.notify_one();
        });
        const auto firstId = transport.Start(first.string(), ITransport::Gain {}, ITransport::StartMode::Immediate);
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return playing; });
        lock.unlock();
        const auto secondId = transport.PrepareNextTrack(second.string(), ITransport::Gain {});
        if (!nextPrepared()) {
            return false;
        }
        lock.lock();
        changed.wait(lock, [&] { return stopped; });
        for (const auto& [uri, id] : events) {
            if ((uri == first.string() && id != firstId) || (uri == second.string() && id != secondId)) {
                return false;
            }
        }
        if (!firstId || !secondId || firstId == secondId || stoppedStream != secondId ||
            streamStarts != std::vector<StreamId> { firstId, secondId })
        {
            std::fputs("Stream events did not follow the prepared player\n", stderr);
            return false;
        }
        lock.unlock();
        /* the second stream already played. a late edit cannot cancel it. */
        return !transport.CancelNextTrack(secondId) && read(nullptr, 0) > 0;
    }

    bool checkGapless(const std::vector<CapturedFrame>& frames) {
        const auto expected = gaplessFirst + gaplessSecond;
        const auto tail = std::find_if(frames.rbegin(), frames.rend(), [](const auto& frame) {
            return !frame.underrun;
        });
        const auto captured = static_cast<std::size_t>(tail.base() - frames.begin());
        if (captured != expected) {
            std::fprintf(stderr, "Gapless timeline has %zu frames; expected %zu\n", captured, expected);
            return false;
        }
        for (std::size_t i = 0; i < expected; ++i) {
            const auto [left, right] = ramp(i);
            if (frames[i].underrun || frames[i].interrupted ||
                std::abs(frames[i].left - static_cast<float>(left) / pcmScale) > sampleTolerance ||
                std::abs(frames[i].right - static_cast<float>(right) / pcmScale) > sampleTolerance)
            {
                std::fprintf(stderr, "Gapless PCM differs at frame %zu (track boundary %zu)\n", i, gaplessFirst);
                return false;
            }
        }
        return true;
    }

    bool checkCrossfade(const std::vector<CapturedFrame>& frames, double seconds) {
        const float fullLevel = static_cast<float>(signalLevel) / pcmScale;
        const float audible = fullLevel * 0.08f;

        /* Each track occupies its own channel, exposing the two gain envelopes. */
        const auto overlapStart = std::find_if(frames.begin(), frames.end(), [=](const auto& frame) {
            return frame.left > audible && frame.right > audible;
        });
        if (overlapStart == frames.end()) {
            std::fputs("Crossfade never played both tracks together\n", stderr);
            return false;
        }
        const auto overlapEnd = std::find_if(overlapStart, frames.end(), [=](const auto& frame) {
            return frame.left <= audible || frame.right <= audible;
        });

        /* allow for the block containing the mix point and for the gain
        thresholds used to identify the audible overlap. */
        const auto start = static_cast<double>(overlapStart - frames.begin()) / sampleRate;
        const auto duration = static_cast<double>(overlapEnd - overlapStart) / sampleRate;
        const double expectedStart = static_cast<double>(crossfadeLength) / sampleRate - seconds;
        if (start < expectedStart - 0.2 || start > expectedStart + 0.4 ||
            duration < seconds * 0.7 || duration > seconds)
        {
            std::fprintf(stderr, "Crossfade overlap started at %.3fs and lasted %.3fs\n", start, duration);
            return false;
        }

        const auto& middle = *(overlapStart + (overlapEnd - overlapStart) / 2);
        const auto& incoming = *(overlapEnd - 1);
        const auto& outgoing = *overlapStart;
        if (outgoing.left < fullLevel * 0.7f || outgoing.right > fullLevel * 0.3f ||
            incoming.left > fullLevel * 0.3f || incoming.right < fullLevel * 0.7f ||
            middle.left < fullLevel * 0.25f || middle.right < fullLevel * 0.25f ||
            middle.left > fullLevel * 0.75f || middle.right > fullLevel * 0.75f)
        {
            std::fputs("Crossfade did not exchange the two track gains\n", stderr);
            return false;
        }

        /* each channel isolates one deck. their combined power should stay
        near the solo level through the middle of the transition. */
        const auto power = middle.left * middle.left + middle.right * middle.right;
        if (std::abs(power / (fullLevel * fullLevel) - 1.0f) > 0.15f) {
            std::fputs("Crossfade power changed at the midpoint\n", stderr);
            return false;
        }

        for (auto sample = overlapStart + 1; sample != overlapEnd; ++sample) {
            const auto& previous = *(sample - 1);
            if (sample->left > previous.left + sampleTolerance ||
                sample->right < previous.right - sampleTolerance)
            {
                std::fputs("Crossfade changed gain direction during the overlap\n", stderr);
                return false;
            }
        }

        const auto afterFade = overlapEnd - frames.begin() + sampleRate;
        if (afterFade >= static_cast<std::ptrdiff_t>(frames.size()) ||
            std::abs(frames[afterFade].left) > sampleTolerance ||
            std::abs(frames[afterFade].right - fullLevel) > sampleTolerance)
        {
            std::fputs("Incoming track did not continue at full volume\n", stderr);
            return false;
        }

        return true;
    }

    bool stressPlayback(void* module, std::string_view mode, const std::filesystem::path& file,
        ReadCapture read, HoldCompletion hold, WaitCapture wait, CountCapture outstanding)
    {
        constexpr int repetitions = 12;
        constexpr int seekSeconds = 4;
        const auto track = [seekSeconds](auto frame) {
            return StereoFrame { static_cast<int16_t>(frame < seekSeconds * sampleRate ? signalLevel : -signalLevel), 0 };
        };
        if (!writeWave(file, crossfadeLength, track)) {
            return false;
        }

        GaplessTransport transport;
        for (int iteration = 0; iteration < (mode == "seek" ? 1 : repetitions); ++iteration) {
            hold(true);
            transport.Start(file.string(), ITransport::Gain {}, ITransport::StartMode::Immediate);
            if (!wait(CaptureEvent::HeldCompletion, Observation::Await)) {
                hold(false);
                std::fputs("Output never held a buffer completion\n", stderr);
                return false;
            }

            if (mode == "seek") {
                const auto holdFlush = moduleSymbol<HoldCompletion>(module, "HoldPcmFlush");
                const auto waitFlush = moduleSymbol<void (*)()>(module, "WaitForHeldPcmFlush");
                if (!holdFlush || !waitFlush) {
                    hold(false);
                    return false;
                }
                holdFlush(true);
                transport.SetPosition(1);
                waitFlush();
                const auto before = read(nullptr, 0);
                transport.SetPosition(seekSeconds);
                holdFlush(false);
                if (!wait(CaptureEvent::Resumed, Observation::Await)) {
                    std::fputs("Output did not resume after the latest seek\n", stderr);
                    return false;
                }
                std::vector<CapturedFrame> frames(read(nullptr, 0));
                read(frames.data(), frames.size());
                if (frames.size() <= before ||
                    std::abs(frames[before].left + static_cast<float>(signalLevel) / pcmScale) > sampleTolerance)
                {
                    std::fputs("PCM from the superseded seek reached output\n", stderr);
                    return false;
                }
                transport.Stop();
            }
            else {
                /* Alternate retaining the output and replacing it with a completion outstanding. */
                if (iteration % 2 == 0) {
                    transport.Stop();
                }
                else {
                    transport.ReloadOutput();
                }
                hold(false);
            }
            if (!wait(CaptureEvent::Balanced, Observation::Await) || outstanding() != 0) {
                std::fprintf(stderr, "Output still owns PCM after iteration %d\n", iteration);
                return false;
            }
        }
        return true;
    }

    /* a track may be stopped while its transport is handling the first PCM
    event. joining the session must wait for that callback to return. */
    bool stopDuringNotification(const std::filesystem::path& file) {
        struct Listener final : Player::EventListener {
            void OnPlayerStarted(Player*) override {
                std::unique_lock lock(this->mutex);
                this->started = true;
                this->changed.notify_all();
                this->changed.wait(lock, [&] { return this->release; });
            }

            void OnPlayerStopped(Player*) override {
                this->finished = true;
            }

            std::mutex mutex;
            std::condition_variable changed;
            bool started = false;
            bool release = false;
            std::atomic_bool finished { false };
        } listener;

        if (!writeWave(file, 137, ramp)) {
            return false;
        }
        PlaybackWorkers playbackWorkers;
        auto output = outputs::SelectedOutput();
        output->Resume();
        auto player = playbackWorkers.Start(std::make_unique<Player>(file.string(), output, Player::Drain::No, listener, Player::Gain {}));
        player->Play();

        std::unique_lock lock(listener.mutex);
        listener.changed.wait(lock, [&] { return listener.started; });
        lock.unlock();
        player.reset();

        std::promise<void> entering;
        auto closing = std::async(std::launch::async, [&] {
            entering.set_value();
            playbackWorkers.Close();
            return listener.finished.load();
        });
        entering.get_future().wait();
        /* even after the caller drops its track, Close must wait for the
        callback using the listener. release it on both success and failure. */
        lock.lock();
        listener.release = true;
        listener.changed.notify_all();
        lock.unlock();
        return closing.get();
    }

    bool replacePreparedTrack(const std::filesystem::path& directory, ReadCapture read,
        HoldCompletion hold, WaitCapture wait, WaitCaptureFrames waitFrames)
    {
        constexpr std::size_t firstFrames = sampleRate + 137;
        constexpr std::size_t nextFrames = sampleRate / 2;
        const auto first = directory / "current.wav";
        const auto superseded = directory / "superseded.wav";
        const auto next = directory / "next.wav";
        if (!writeWave(first, firstFrames, [](auto) { return StereoFrame { signalLevel, 0 }; }) ||
            !writeWave(superseded, nextFrames, [](auto) { return StereoFrame { -signalLevel, 0 }; }) ||
            !writeWave(next, nextFrames, [](auto) { return StereoFrame { 0, signalLevel }; }))
        {
            return false;
        }

        GaplessTransport transport;
        hold(true);
        transport.Start(first.string(), {}, ITransport::StartMode::Immediate);
        if (!wait(CaptureEvent::HeldCompletion, Observation::Await)) {
            hold(false);
            return false;
        }

        /* The bounded output queue keeps the current track away from EOF
           while both commands replace the next player. */
        const auto removed = transport.PrepareNextTrack(superseded.string(), {});
        if (!transport.CancelNextTrack(removed)) {
            hold(false);
            return false;
        }
        transport.PrepareNextTrack(next.string(), {});
        /* a delayed cancellation for the removed occurrence leaves the new one intact. */
        transport.CancelNextTrack(removed);
        hold(false);
        const bool captured = waitFrames(firstFrames + nextFrames);
        transport.Stop();
        if (!captured) {
            return false;
        }

        std::vector<CapturedFrame> frames(read(nullptr, 0));
        read(frames.data(), frames.size());
        const float level = static_cast<float>(signalLevel) / pcmScale;
        for (std::size_t i = 0; i < firstFrames + nextFrames; ++i) {
            const bool current = i < firstFrames;
            if (frames[i].underrun ||
                std::abs(frames[i].left - (current ? level : 0.0f)) > sampleTolerance ||
                std::abs(frames[i].right - (current ? 0.0f : level)) > sampleTolerance)
            {
                std::fprintf(stderr, "Superseded track or discontinuity at frame %zu\n", i);
                return false;
            }
        }
        return true;
    }

    /* backend failures after ownership transfer must stop the session, return
    pending buffers, and publish failure instead of EOF or automatic next-track
    playback. CTest bounds worker cleanup as a final deadlock safeguard. */
    bool failOutput(const std::filesystem::path& file, bool callbackFailure) {
        if (!writeWave(file, sampleRate, [](auto) { return StereoFrame {}; })) {
            return false;
        }
        const char* key = callbackFailure ? "MUSIKCORE_TEST_OUTPUT_COMPLETION_ERROR" : "MUSIKCORE_TEST_OUTPUT_QUEUE_ERROR";
#ifdef _WIN32
        _putenv_s(key, "1");
#else
        setenv(key, "1", 1);
#endif
        GaplessTransport transport;
        std::mutex mutex;
        std::condition_variable changed;
        unsigned failures = 0;
        bool finished = false;
        auto connection = transport.StreamEvent.Subscribe([&](auto state, const std::string&, auto) {
            std::lock_guard lock(mutex);
            failures += state == musik::core::audio::StreamState::OutputFailed;
            finished |= state == musik::core::audio::StreamState::Finished;
            changed.notify_all();
        });
        transport.Start(file.string(), {}, ITransport::StartMode::Immediate);
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return failures || finished; });
        }
        transport.Destroy();
#ifdef _WIN32
        _putenv_s(key, "");
#else
        unsetenv(key);
#endif
        return failures == 1 && !finished && Output::InstanceCount() == 0;
    }

    enum class PausedReplacement { Direct, Stop, FailedOpen };

    /* the old track is on the left and its replacement is on the right.
    a paused fade worker would leave the replacement running at zero gain. */
    bool replacePausedCrossfade(const std::filesystem::path& first, const std::filesystem::path& second,
        PausedReplacement action, ReadCapture read, WaitCaptureSignal waitSignal, SetCaptureWindow window)
    {
        CrossfadeTransport transport;
        transport.Start(first.string(), {}, ITransport::StartMode::Immediate);
        if (!waitSignal(0, outgoingSignal) || transport.Pause() != MC_OK) {
            return false;
        }
        if (action == PausedReplacement::Stop) {
            transport.Stop();
        }
        else if (action == PausedReplacement::FailedOpen) {
            std::promise<void> failure;
            auto failed = transport.StreamEvent.Subscribe([&](auto state, const std::string&, auto) {
                if (state == musik::core::audio::StreamState::OpenFailed) {
                    failure.set_value();
                }
            });
            std::atomic_bool claimedPlaying = false;
            auto playing = transport.PlaybackEvent.Subscribe([&](auto state, auto) {
                if (state == musik::core::audio::PlaybackState::Playing) {
                    claimedPlaying = true;
                }
            });
            transport.Start((first.parent_path() / "absent.wav").string(), {}, ITransport::StartMode::Immediate);
            failure.get_future().get();
            if (transport.GetPlaybackState() != musik::core::audio::PlaybackState::Stopped || claimedPlaying.load())
            {
                std::fputs("Failed replacement did not stop cleanly from pause\n", stderr);
                return false;
            }
        }

        const auto start = read(nullptr, 0);
        window(0, replacementMarker);
        transport.Start(second.string(), {}, ITransport::StartMode::Immediate);
        if (!waitSignal(start, replacementMarker)) {
            std::fputs("Replacement PCM never reached its polarity marker\n", stderr);
            return false;
        }
        std::vector<CapturedFrame> frames(read(nullptr, 0));
        read(frames.data(), frames.size());
        const auto replacement = frames.begin() + start;
        const bool audible = std::any_of(replacement, frames.end(), [](const auto& frame) {
            return frame.right > 0.05f;
        });
        const bool oldTrackHeard = std::any_of(replacement, frames.end(), [](const auto& frame) {
            return frame.left > 0.01f;
        });
        if (!audible || (action != PausedReplacement::Direct && oldTrackHeard) ||
            transport.GetPlaybackState() != musik::core::audio::PlaybackState::Playing)
        {
            std::fputs("Replacement track remained silent or a stopped track resumed\n", stderr);
            return false;
        }
        return true;
    }

    /* seeking resumes playback. after seeking past an overlap, the chosen
    track must return to full gain and the previous track must stay silent. */
    bool seekPausedCrossfade(const std::filesystem::path& first, const std::filesystem::path& second,
        ReadCapture read, WaitCapture wait, WaitCaptureSignal waitSignal, SetCaptureWindow window)
    {
        BufferedCrossfadeTransport transport(second, window, overlapSignal);
        transport.Start(first.string(), {}, ITransport::StartMode::Immediate);
        if (!waitSignal(0, [](const CapturedFrame& frame) { return frame.left > 0.05f; })) {
            std::fprintf(stderr, "First track never became audible (captured %zu)\n",
                read(nullptr, 0));
            return false;
        }
        transport.Start(second.string(), {}, ITransport::StartMode::Immediate);
        if (!wait(CaptureEvent::Overlap, Observation::Await)) {
            std::fprintf(stderr, "No crossfade overlap after starting second track (captured %zu frames)\n", read(nullptr, 0));
            return false;
        }
        const auto paused = transport.Pause();
        if (paused != MC_OK) {
            std::fprintf(stderr, "Pause during overlap returned %d\n", static_cast<int>(paused));
            return false;
        }
        const auto start = read(nullptr, 0);
        transport.SetPosition(2.0);
        window(0, incomingFullGain);
        const auto fullGain = [](const CapturedFrame& frame) {
            return frame.right > 0.475f && std::abs(frame.left) < sampleTolerance;
        };
        const bool reachedFullGain = waitSignal(start, fullGain);
        const auto state = transport.GetPlaybackState();
        if (!reachedFullGain || state != musik::core::audio::PlaybackState::Playing) {
            std::fprintf(stderr, "After seek: full gain=%d, frames before=%zu now=%zu, state=%d stream=%d position=%.3fs\n",
                reachedFullGain, start, read(nullptr, 0), static_cast<int>(state),
                static_cast<int>(transport.GetStreamState()), transport.Position());
            return false;
        }
        return true;
    }

    /* act on the initial open so decoder readiness always arrives after the
    command. an explicit pause stays paused; restoring a position during
    Prepare leaves the track ready for the listener's first Play. */
    bool checkCrossfadeOpenIntent(const std::filesystem::path& file, ITransport::StartMode start) {
        CrossfadeTransport transport;
        const bool prepare = start == ITransport::StartMode::Wait;
        std::promise<void> buffered;
        auto ready = buffered.get_future();
        mc_result command = MC_OK;
        auto subscription = transport.StreamEvent.Subscribe([&](auto state, const std::string&, auto) {
            if (state == musik::core::audio::StreamState::Buffering) {
                if (prepare) {
                    transport.SetPosition(0.25);
                }
                else {
                    command = transport.Pause();
                }
            }
            else if (state == musik::core::audio::StreamState::Buffered) {
                buffered.set_value();
            }
        });
        transport.Start(file.string(), {}, start);
        const auto expected = prepare ? musik::core::audio::PlaybackState::Prepared : musik::core::audio::PlaybackState::Paused;
        ready.get();
        return command == MC_OK &&
            transport.GetPlaybackState() == expected && transport.Resume() == MC_OK;
    }

    /* a failed device control must reach the C API without publishing a
    playback state that the device never entered. */
    bool checkDeviceControls(const std::filesystem::path& file, bool fade, CoreRuntime& runtime,
        SetControlFailure setFailure)
    {
        std::shared_ptr<ITransport> transport;
        if (fade) {
            transport = std::make_shared<CrossfadeTransport>();
        }
        else {
            transport = std::make_shared<GaplessTransport>();
        }
        LocalPlaybackService service(runtime.Queue(), musik::core::library::DefaultLocalService(), transport);
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        api::Context context(options);
        /* this fixture supplies the playback service itself, so no managed service has bound the dispatcher. */
        if (mc_context_bind_dispatcher(context.Get()) != MC_OK) {
            return false;
        }
        auto playback = OpenFixturePlayback(*context.Get(), service);
        std::promise<void> started;
        auto connection = transport->PlaybackEvent.Subscribe([&](auto state, auto) {
            if (state == musik::core::audio::PlaybackState::Playing) {
                started.set_value();
            }
        });
        transport->Start(file.string(), {}, ITransport::StartMode::Immediate);
        started.get_future().get();
        connection = {};

        setFailure(ControlFailure::Pause);
        if (playback.Control(MC_PLAYBACK_PAUSE) != MC_ERROR_IO ||
            playback.Control(MC_PLAYBACK_TOGGLE_PAUSE) != MC_ERROR_IO ||
            transport->GetPlaybackState() != musik::core::audio::PlaybackState::Playing)
        {
            std::fputs("Failed device pause was reported as a successful transition\n", stderr);
            return false;
        }
        setFailure(ControlFailure::None);
        if (playback.Control(MC_PLAYBACK_TOGGLE_PAUSE) != MC_OK) {
            return false;
        }
        setFailure(ControlFailure::Resume);
        if (playback.Control(MC_PLAYBACK_RESUME) != MC_ERROR_IO ||
            playback.Control(MC_PLAYBACK_TOGGLE_PAUSE) != MC_ERROR_IO ||
            transport->GetPlaybackState() != musik::core::audio::PlaybackState::Paused)
        {
            std::fputs("Failed device resume was reported as a successful transition\n", stderr);
            return false;
        }
        setFailure(ControlFailure::None);
        return playback.Control(MC_PLAYBACK_TOGGLE_PAUSE) == MC_OK &&
            transport->GetPlaybackState() == musik::core::audio::PlaybackState::Playing;
    }

    /* read known PCM back from the output of a public URI player. the C
    decoder publishes EOF with its last samples. both a malformed empty block
    and a later read error must surface as failure rather than normal EOF. */
    bool checkDecoderPlayback(const std::filesystem::path& directory, ReadCapture read, WaitCapture wait) {
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_PLUGINS;
        api::Context context(options);
        api::Player player(context);
        auto listener = player.RegisterListener([](const mc_player_event&) {});

        for (const auto* name : { "samples.bytes", "empty-more.bytes", "read-error.bytes" }) {
            const bool complete = std::string_view(name) == "samples.bytes";
            const auto path = directory / name;
            constexpr size_t frameCount = 48001;
            {
                std::ofstream file(path, std::ios::binary);
                for (size_t frame = 0; frame < frameCount; ++frame) {
                    file.put(static_cast<char>(1 + frame % 127));
                }
                if (!file) {
                    return false;
                }
            }
            if (player.Play(path.string()) != MC_OK) {
                return false;
            }
            mc_player_state state {};
            if (!AwaitTestHost(host, [&] {
                    context.Dispatch();
                    state = player.Snapshot().state;
                    return state == MC_PLAYER_FINISHED || state == MC_PLAYER_FAILED;
                }) || state != (complete ? MC_PLAYER_FINISHED : MC_PLAYER_FAILED)) {
                std::fprintf(stderr, "%s ended in unexpected player state %d\n", name, static_cast<int>(state));
                return false;
            }
            if (complete) {
                std::vector<CapturedFrame> frames(read(nullptr, 0));
                read(frames.data(), frames.size());
                size_t index = 0;
                for (const auto& frame : frames) {
                    if (frame.underrun) {
                        continue;
                    }
                    const auto expected = static_cast<float>(1 + index % 127) / 256;
                    if (frame.left != expected || frame.right != expected) {
                        return false;
                    }
                    ++index;
                }
                if (index != frameCount) {
                    return false;
                }
            }
        }
        /* the fixture signals from inside the decoder's first input read.
        shutdown must wake that call and destroy its source before plugin unload. */
        if (player.Play(stalledDecoderInput) != MC_OK || !wait(CaptureEvent::SourceOpening, Observation::Await)) {
            return false;
        }
        return context.Shutdown() == MC_OK && wait(CaptureEvent::SourceInterrupted, Observation::Await) &&
            wait(CaptureEvent::SourceReleased, Observation::Await);
    }

    /* feed the two mixer inputs independently so the outgoing decoder can
    arrive late or fail at a known point in the fade. */
    bool checkOutgoingInput(std::string_view mode, WaitCaptureFrames wait, ReadCapture read, void* module) {
        auto output = outputs::SelectedOutput();
        auto mixer = std::make_shared<Crossfader>(output);
        struct Destination : Player::WriterFactory {
            explicit Destination(Crossfader& mixer) : mixer(mixer) {}
            std::unique_ptr<Writer> CreateInput(Player& player) override {
                auto input = this->mixer.CreateInput(player);
                this->input = input.get();
                return input;
            }
            Crossfader& mixer;
            Writer* input = nullptr;
        } a(*mixer), b(*mixer);
        Player::EventListener listener;
        Player outgoing("", output, Player::Drain::Yes, listener, {}, &a);
        Player current("", output, Player::Drain::Yes, listener, {}, &b);
        constexpr size_t frames = 2048;
        auto feed = [&](Writer& input, int channel, float level = 0.5f) {
            auto block = std::make_unique<Buffer>();
            block->SetSampleRate(sampleRate);
            block->SetChannels(2);
            block->SetSamples(frames * 2);
            for (size_t i = 0; i < frames; ++i) {
                block->BufferPointer()[2 * i + channel] = level;
                block->BufferPointer()[2 * i + 1 - channel] = 0;
            }
            if (input.TryQueueAudioBuffer(*block) != MC_OK) {
                return false;
            }
            block.release(); /* the player recycled the accepted buffer. */
            return true;
        };

        if (output->Resume() != MC_OK) {
            return false;
        }
        if (mode == "replaced_write" || mode == "overlapping_write") {
            const auto hold = moduleSymbol<HoldCompletion>(module, "HoldPcmPrepare");
            const auto event = moduleSymbol<WaitCapture>(module, "WaitPcmCapture");
            if (!hold || !event) {
                return false;
            }
            hold(true);
            const bool preparing = feed(*a.input, 0) && event(CaptureEvent::Preparing, Observation::Await);
            /* the mixer has taken the first block. distinguish it from the
            next block that the decoder supplies before the fade starts. */
            const bool overlap = mode == "overlapping_write";
            const bool staged = preparing && (!overlap || feed(*a.input, 0, 0.25f));
            mixer->StartTransition(outgoing, current);
            if (!overlap) {
                a.input->Revoke();
            }
            hold(false);
            if (!staged || !feed(*b.input, 1) || !wait(frames)) {
                return false;
            }
            std::vector<CapturedFrame> captured(read(nullptr, 0));
            read(captured.data(), captured.size());
            if (overlap) {
                if (!std::all_of(captured.begin(), captured.begin() + frames, [](const auto& frame) {
                        return frame.left == 0.5f && frame.right == 0;
                    }))
                {
                    std::fputs("Crossfade skipped the pending outgoing block\n", stderr);
                    return false;
                }
                if (!wait(2 * frames)) {
                    return false;
                }
                captured.resize(2 * frames);
                read(captured.data(), captured.size());
                return captured[frames].left == 0.25f && captured.back().right > 0;
            }
            if (std::ranges::any_of(captured, [](const auto& frame) { return frame.left != 0; })) {
                std::fputs("Replaced input submitted old PCM after the handoff\n", stderr);
                return false;
            }
            return std::ranges::any_of(captured, [](const auto& frame) { return frame.right > 0; });
        }
        mixer->StartTransition(outgoing, current);
        if (mode == "outgoing_seek" && a.input->ResetForSeek() != MC_ERROR_CANCELLED) {
            std::fputs("Outgoing input reset the replacement output\n", stderr);
            return false;
        }
        const bool fail = mode == "failed_outgoing";
        if (fail && (!feed(*a.input, 0) || !feed(*b.input, 1) || !wait(frames) ||
            a.input->StopAfterFailure() != MC_OK))
        {
            return false;
        }
        if (!feed(*b.input, 1) || !wait(fail ? 2 * frames : frames)) {
            std::fputs("Current audio did not reach the device with the outgoing input unavailable\n", stderr);
            return false;
        }
        if (fail) {
            return true;
        }
        if (!feed(*a.input, 0) || !feed(*b.input, 1) || !wait(2 * frames)) {
            std::fputs("Late outgoing input could not rejoin the fade\n", stderr);
            return false;
        }
        std::vector<CapturedFrame> captured(read(nullptr, 0));
        read(captured.data(), captured.size());
        return std::ranges::any_of(captured, [](const auto& frame) {
            return frame.left > 0 && frame.right > 0;
        });
    }

    bool checkStalledSeek(WaitCapture wait) {
        CoreRuntime runtime;
        GaplessTransport transport;
        transport.Start(stalledDuringSeek, {}, ITransport::StartMode::Immediate);
        if (!wait(CaptureEvent::FirstFrame, Observation::Await)) {
            std::fputs("No PCM before seek\n", stderr);
            return false;
        }

        /* sample the same position the UI reads after output has flushed
        but before the decoder can tell us where it landed. */
        constexpr double target = 12;
        transport.SetPosition(target);
        if (!wait(CaptureEvent::SourceOpening, Observation::Await)) {
            std::fputs("Decoder never reached the seek gate\n", stderr);
            return false;
        }
        const auto position = transport.Position();
        transport.Stop();
        if (position != target) {
            std::fprintf(stderr, "Position jumped back to %.2f during seek to %.2f\n", position, target);
            return false;
        }
        return true;
    }

    bool checkReadAhead(SetCaptureWindow window, WaitCapture wait, WaitCaptureFrames frames, ReadCapture read) {
        CoreRuntime runtime;
        GaplessTransport transport;

        /* hold the device after its first pull. the source stalls at two
        seconds, beyond the startup prebuffer and the device queue. */
        window(0, [](const CapturedFrame&) {
            return true;
        });
        transport.Start(stalledDuringPlayback, {}, ITransport::StartMode::Immediate);
        wait(CaptureEvent::FirstFrame, Observation::Await);
        std::fputs("Waiting for read-ahead while the output queue is full\n", stderr);
        wait(CaptureEvent::SourceOpening, Observation::Await);

        /* leave the read blocked. audio decoded after startup must be
        playable without waiting for another byte from the source. */
        window(0, nullptr);
        constexpr auto beyondStartup = sampleRate * 7 / 4;
        std::fputs("Waiting for queued PCM while the decoder is blocked\n", stderr);
        frames(beyondStartup);
        std::vector<CapturedFrame> captured(beyondStartup);
        read(captured.data(), captured.size());
        transport.Stop();
        wait(CaptureEvent::SourceInterrupted, Observation::Await);
        wait(CaptureEvent::SourceReleased, Observation::Await);
        return std::all_of(captured.begin(), captured.end(), [](const CapturedFrame& frame) {
            return !frame.underrun && frame.left > 0 && frame.right > 0;
        });
    }

    /* the byte decoder maps one unsigned byte to one mono float. */
    constexpr float expectedSample(size_t frame) {
        return readAheadByte(frame) / 256.0f;
    }

    bool checkSustainedReadAhead(
        bool seek, SetCaptureWindow window, WaitCapture wait, WaitCaptureFrames frames, ReadCapture read) {
        CoreRuntime runtime;
        GaplessTransport transport;

        /* hold on the marker at six seconds. the reader must use returned
        slices to reach the ten-second gate without more device pulls. */
        window(0, [](const CapturedFrame& frame) {
            return frame.left == expectedSample(holdOutputFrame);
        });
        transport.Start(readAheadSource, {}, ITransport::StartMode::Immediate);
        frames(holdOutputFrame + 1);
        wait(CaptureEvent::SourceOpening, Observation::Await);
        const auto held = read(nullptr, 0);
        constexpr auto minimumReserve = 3 * sampleRate;
        if (held > blockedReadFrame - minimumReserve) {
            std::fprintf(stderr, "Device advanced past the hold marker to frame %zu\n", held);
            return false;
        }

        size_t first = 0;
        size_t expected = 0;
        size_t end = blockedReadFrame - sampleRate / 2;
        if (seek) {
            /* only the pending seek can wake the read. keep the device
            still until the old queue is flushed, then check the first
            new sample and the following second. */
            constexpr int targetSeconds = 12;
            transport.SetPosition(targetSeconds);
            wait(CaptureEvent::Stop, Observation::Await);
            first = held;
            expected = targetSeconds * sampleRate;
            end = first + sampleRate;
        }

        window(0, nullptr);
        frames(end);
        std::vector<CapturedFrame> captured(end);
        read(captured.data(), captured.size());
        transport.Stop();
        wait(CaptureEvent::SourceReleased, Observation::Await);

        for (size_t i = first; i < end; ++i, ++expected) {
            const auto sample = expectedSample(expected);
            const auto& frame = captured[i];
            if (frame.underrun || frame.left != sample || frame.right != sample) {
                std::fprintf(stderr, "Incorrect PCM at output frame %zu, expected source frame %zu\n", i, expected);
                return false;
            }
        }
        return true;
    }

    /* check the stream handoff directly. stopping a failed player can
    discard buffers already accepted by the device. */
    bool checkReadAheadFailure(WaitCapture wait, void (*release)()) {
        CoreRuntime runtime;
        auto output = outputs::SelectedOutput();
        auto stream = Stream::Create();
        if (!stream->OpenStream(readAheadSource, output.get())) {
            return false;
        }

        size_t frame = 0;
        bool released = false;
        while (auto* buffer = stream->GetNextPlaybackBuffer()) {
            if (!released && frame >= holdOutputFrame) {
                /* several seconds of PCM are still queued. let the read
                fail partway through the last slice. */
                wait(CaptureEvent::SourceOpening, Observation::Await);
                release();
                released = true;
            }
            bool valid = stream->DecodeStatus() == MC_OK;
            for (long i = 0; i < buffer->Samples(); ++i) {
                if (buffer->BufferPointer()[i] != expectedSample(frame++)) {
                    valid = false;
                    break;
                }
            }
            stream->RecycleBuffer(buffer);
            if (!valid) {
                std::fprintf(stderr, "Incorrect queued PCM or premature decoder failure at frame %zu\n", frame);
                return false;
            }
        }
        if (!released || frame != blockedReadFrame || stream->DecodeStatus() != MC_ERROR_IO) {
            std::fprintf(stderr, "Read failed after %zu frames with status %d\n", frame, stream->DecodeStatus());
            return false;
        }
        return true;
    }

    bool checkStalledPlayback(WaitCapture wait, void (*failOutput)()) {
        CoreRuntime runtime;
        CrossfadeTransport transport;
        std::promise<void> playing;
        std::promise<void> stopped;
        std::atomic<bool> destroyed = false;
        std::atomic<bool> failed = false;
        auto events = transport.StreamEvent.Subscribe([&](StreamState state, std::string, auto) {
            if (state == StreamState::Destroyed) {
                destroyed = true;
            }
            if (state == StreamState::OutputFailed) {
                failed = true;
            }
        });
        auto playback = transport.PlaybackEvent.Subscribe([&](PlaybackState state, auto) {
            if (state == PlaybackState::Playing) {
                playing.set_value();
            }
            else if (state == PlaybackState::Stopped) {
                stopped.set_value();
            }
        });
        transport.Start(failOutput ? failedDuringPlayback : stalledDuringPlayback, {}, ITransport::StartMode::Immediate);
        /* read-ahead can reach the stall before the first device completion.
        stopping then would leave the transport in its initial stopped state
        without a state change to observe. */
        playing.get_future().get();
        if (!wait(CaptureEvent::SourceOpening, Observation::Await)) {
            std::fputs("Decoder never reached its mid-track read gate\n", stderr);
            return false;
        }
        if (failOutput) {
            failOutput();
        }
        else {
            transport.Stop();
            if (!wait(CaptureEvent::SourceInterrupted, Observation::Current)) {
                std::fputs("Explicit Stop returned before interrupting the reader\n", stderr);
                return false;
            }
        }
        stopped.get_future().get();
        if (!wait(CaptureEvent::SourceInterrupted, Observation::Await) ||
            !wait(CaptureEvent::Balanced, Observation::Await) || !wait(CaptureEvent::SourceReleased, Observation::Await) ||
            !destroyed || (failOutput && !failed))
        {
            std::fputs("Blocked decoder outlived Stop or device failure, or missed terminal events\n", stderr);
            return false;
        }
        return true;
    }

    /* keep an accepted token on the shared device while a decoder blocks.
    stopping the reader with Drain::Yes must let the device finish that token. */
    bool drainInterruptedDecoder(WaitCapture wait, HoldCompletion hold) {
        CoreRuntime runtime;
        auto output = outputs::SelectedOutput();
        struct Sink final : Output::Writer::CompletionSink {
            void CompleteBuffer(audio::Buffer*, mc_result result) override { outcome = result; }
            mc_result outcome = MC_ERROR_IN_FLIGHT;
        } sink;
        std::array<float, 2> samples {};
        Buffer tail(samples.data(), samples.size());
        tail.SetSampleRate(sampleRate);
        Output::Writer previous(*output, sink);
        Player::EventListener listener;
        PlaybackWorkers workers;

        hold(true);
        if (output->Resume() != MC_OK || previous.TryQueueAudioBuffer(tail) != MC_OK) {
            hold(false);
            return false;
        }
        auto track = workers.Start(std::make_unique<Player>(stalledDecoderInput, output, Player::Drain::Yes, listener, Player::Gain {}));
        track->Play();
        const bool blocked = wait(CaptureEvent::HeldCompletion, Observation::Await) && wait(CaptureEvent::SourceOpening, Observation::Await);
        track->RequestStop(Player::Drain::Yes);
        const bool draining = blocked && wait(CaptureEvent::Draining, Observation::Await);
        hold(false);
        const bool balanced = wait(CaptureEvent::Balanced, Observation::Await);
        previous.ProcessCompletions();
        if (!balanced || !draining || sink.outcome != MC_OK) {
            std::fprintf(stderr, "interrupted decoder lost output drain (blocked=%d, drain=%d, completion=%d)\n",
                blocked, draining, sink.outcome);
            return false;
        }
        return true;
    }

    bool checkUriControlErrors(api::Player& player, SetControlFailure setFailure) {
        setFailure(ControlFailure::Pause);
        if (player.Pause() != MC_ERROR_IO || player.Snapshot().state != MC_PLAYER_PLAYING) {
            std::fputs("URI player lost the device pause error or changed state\n", stderr);
            return false;
        }
        setFailure(ControlFailure::None);
        if (player.Pause() != MC_OK) {
            return false;
        }

        setFailure(ControlFailure::Resume);
        if (player.Resume() != MC_ERROR_IO || player.Snapshot().state != MC_PLAYER_PAUSED) {
            std::fputs("URI player lost the device resume error or changed state\n", stderr);
            return false;
        }
        setFailure(ControlFailure::None);
        return player.Resume() == MC_OK;
    }

    /* URI players bypass the library playback service. an unsuccessful
    device command must reach this caller with its previous state intact. */
    bool checkUriControls(SetControlFailure setFailure) {
        runtime::MessageQueue host;
        auto options = TestHostOptions(host);
        options.services = MC_SERVICE_PLUGINS;
        api::Context context(options);
        api::Player player(context);
        auto listener = player.RegisterListener([](const mc_player_event&) {});
        mc_player_state state {};
        /* the source supplies playable audio, then blocks until stopped so
        EOF cannot race the host's control commands. */
        const bool playing = player.Play(stalledDuringPlayback) == MC_OK &&
            AwaitTestHost(host, [&] {
                context.Dispatch();
                state = player.Snapshot().state;
                return state == MC_PLAYER_PLAYING || state == MC_PLAYER_FAILED || state == MC_PLAYER_FINISHED;
            }) && state == MC_PLAYER_PLAYING;
        if (!playing) {
            std::fprintf(stderr, "URI player never reached playing (state %d)\n", static_cast<int>(state));
            return false;
        }
        return checkUriControlErrors(player, setFailure) && player.Stop() == MC_OK;
    }

    /* a plugin can hold a write until Stop. the control thread must stay
    available to issue that Stop even if someone first asks it to pause. */
    bool stopBlockedControl(const std::filesystem::path& file, WaitCapture wait, void (*gateQueue)()) {
        GaplessTransport transport;
        transport.Start(file.string(), {}, ITransport::StartMode::Immediate);
        gateQueue();
        if (!wait(CaptureEvent::HeldRetiredQueue, Observation::Await)) {
            std::fputs("Output never entered the blocked write\n", stderr);
            return false;
        }

        auto control = std::async(std::launch::async, [&] {
            const auto result = transport.Pause();
            transport.SetVolume(0.25);
            transport.Stop();
            return result;
        });
        return control.get() == MC_ERROR_IN_FLIGHT &&
            transport.GetPlaybackState() == musik::core::audio::PlaybackState::Stopped;
    }

    struct ProcessUsage {
        double user;
        double system;
        std::size_t peak;
    };

    bool readProcessUsage(ProcessUsage& result) {
#ifdef _WIN32
        FILETIME start, exit, system, user;
        PROCESS_MEMORY_COUNTERS memory {};
        if (!GetProcessTimes(GetCurrentProcess(), &start, &exit, &system, &user) ||
            !K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        {
            return false;
        }
        const auto millis = [](FILETIME value) {
            return ((static_cast<uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime) / 10000.0;
        };
        result = { millis(user), millis(system), memory.PeakWorkingSetSize };
#else
        rusage usage {};
        if (getrusage(RUSAGE_SELF, &usage) != 0) {
            return false;
        }
        const auto millis = [](timeval value) { return value.tv_sec * 1000.0 + value.tv_usec / 1000.0; };
        std::size_t peak = usage.ru_maxrss;
#ifndef __APPLE__
        peak *= 1024;
#endif
        result = { millis(usage.ru_utime), millis(usage.ru_stime), peak };
#endif
        return true;
    }

    bool benchmarkPlayback(const std::filesystem::path& first, const std::filesystem::path& second,
        StoreCapture store, WaitCaptureFrames waitFrames, CountCapture audible)
    {
        constexpr auto frames = gaplessFirst + gaplessSecond;
        store(false);
        ProcessUsage before {};
        if (!readProcessUsage(before)) {
            return false;
        }
        const auto started = Clock::now();
        {
            GaplessTransport transport;
            transport.Start(first.string(), {}, ITransport::StartMode::Immediate);
            transport.PrepareNextTrack(second.string(), {});
            if (!waitFrames(frames)) {
                transport.Stop();
                return false;
            }
            transport.Stop();
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        ProcessUsage after {};
        if (!readProcessUsage(after) || audible() != frames) {
            std::fprintf(stderr, "Benchmark rendered %zu of %zu expected PCM frames\n", audible(), frames);
            return false;
        }
        const auto userMs = after.user - before.user;
        const auto systemMs = after.system - before.system;
        std::printf("playback-benchmark {\"frames\":%zu,\"wallMs\":%.3f,\"cpuMs\":%.3f,"
            "\"userMs\":%.3f,\"systemMs\":%.3f,\"startPeakRssBytes\":%zu,\"peakRssBytes\":%zu}\n",
            frames, elapsed, userMs + systemMs, userMs, systemMs, before.peak, after.peak);
        return true;
    }

    bool destroyPausedCrossfade(const std::filesystem::path& first, const std::filesystem::path& second,
        WaitCapture wait, SetControlFailure setFailure, CoreRuntime& runtime, bool throughService, bool shortSource)
    {
        auto transport = std::make_shared<CrossfadeTransport>();
        std::unique_ptr<LocalPlaybackService> service;
        if (throughService) {
            service = std::make_unique<LocalPlaybackService>(runtime.Queue(),
                musik::core::library::DefaultLocalService(), transport);
        }
        transport->Start(first.string(), {}, ITransport::StartMode::Immediate);
        if (!shortSource) {
            transport->PrepareNextTrack(second.string(), {});
        }
        const auto ready = shortSource ? CaptureEvent::FirstFrame : CaptureEvent::Overlap;
        if (!wait(ready, Observation::Await)) {
            std::fputs("Output never reached the requested playback state\n", stderr);
            return false;
        }
        if (!throughService) {
            setFailure(ControlFailure::Pause);
            if (transport->Pause() != MC_ERROR_IO ||
                transport->GetPlaybackState() != musik::core::audio::PlaybackState::Playing) {
                return false;
            }
            setFailure(ControlFailure::None);
        }
        if (transport->Pause() != MC_OK || !wait(CaptureEvent::OnlyOneOutputPaused, Observation::Current)) {
            std::fputs("Could not pause the output teardown fixture\n", stderr);
            return false;
        }

        if (shortSource) {
            /* stopping a short/non-fadeable track must retain cancellation
            access until terminal cleanup has joined its retired player. */
            transport->Stop();
        }
        if (service) {
            /* managed shutdown joins producers before destroying transports.
            it must cancel paused fades while the transport is still alive. */
            service->Shutdown();
            if (Output::InstanceCount() != 0) {
                std::fputs("Playback shutdown retained a C output instance\n", stderr);
                return false;
            }
        }
        std::fputs("Destroying the transport with both fades paused\n", stderr);
        transport.reset();
        return true;
    }

    bool destroyBlockedRetiredCrossfade(const std::filesystem::path& first, const std::filesystem::path& second,
        WaitCapture wait, void (*gateQueue)(), CoreRuntime& runtime, SetCaptureWindow window)
    {
        auto transport = std::make_shared<BufferedCrossfadeTransport>(second, window, overlapSignal);
        LocalPlaybackService service(runtime.Queue(), musik::core::library::DefaultLocalService(), transport);
        transport->Start(first.string(), {}, ITransport::StartMode::Immediate);
        if (!wait(CaptureEvent::FirstFrame, Observation::Await)) {
            std::fputs("First crossfade output did not start\n", stderr);
            return false;
        }
        transport->Start(second.string(), {}, ITransport::StartMode::Immediate);
        if (!wait(CaptureEvent::Overlap, Observation::Await)) {
            std::fputs("Replacement did not overlap the outgoing track\n", stderr);
            return false;
        }
        gateQueue();
        window(0, nullptr);
        if (!wait(CaptureEvent::HeldRetiredQueue, Observation::Await)) {
            std::fputs("Retired output did not enter the producer gate\n", stderr);
            std::abort();
        }

        /* shutdown must interrupt the shared output even during an overlap. */
        std::mutex mutex;
        std::condition_variable changed;
        bool destroyed = false;
        std::thread shutdown([&] {
            service.Shutdown();
            std::lock_guard lock(mutex);
            destroyed = true;
            changed.notify_all();
        });
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return destroyed; });
        }
        shutdown.join();
        return Output::InstanceCount() == 0;
    }

    bool checkSlowSkip(const std::filesystem::path& first, WaitCapture wait, ReadCapture read,
        WaitCaptureFrames waitAudible)
    {
        CrossfadeTransport transport;
        transport.Start(first.string(), {}, ITransport::StartMode::Immediate);
        /* let the initial fade-in finish so any later decrease comes from
        retiring this track. count real PCM, excluding device underruns. */
        if (!waitAudible(static_cast<size_t>(prefs::DefaultCrossfadeDurationMs * sampleRate / 1000) + 1)) {
            std::fputs("Outgoing track never completed its fade-in\n", stderr);
            return false;
        }
        const auto before = read(nullptr, 0);
        transport.Start(stalledSource, {}, ITransport::StartMode::Immediate);
        if (!wait(CaptureEvent::SourceOpening, Observation::Await)) {
            return false;
        }
        /* observe retirement before cleanup can stop the output itself. */
        const bool retired = wait(CaptureEvent::Stop, Observation::Await) && wait(CaptureEvent::Balanced, Observation::Await);
        std::vector<CapturedFrame> captured(read(nullptr, 0));
        read(captured.data(), captured.size());
        transport.Stop();
        if (!retired) {
            std::fputs("Output never retired while the replacement decoder was held open\n", stderr);
            return false;
        }
        constexpr float fullLevel = static_cast<float>(signalLevel) / pcmScale;
        float previous = fullLevel;
        bool attenuated = false;
        for (size_t i = before; i < captured.size(); ++i) {
            const auto& frame = captured[i];
            if (frame.underrun) {
                continue;
            }
            if (frame.left > previous + sampleTolerance || frame.left < -sampleTolerance ||
                std::abs(frame.right) > sampleTolerance)
            {
                std::fputs("Outgoing PCM did not fade monotonically during the stalled skip\n", stderr);
                return false;
            }
            attenuated |= frame.left > sampleTolerance && frame.left < fullLevel - sampleTolerance;
            previous = frame.left;
        }
        if (!attenuated) {
            std::fputs("No fading PCM captured before output retirement\n", stderr);
        }
        return attenuated;
    }

    bool failPreparedCrossfade(const std::filesystem::path& first, WaitCapture wait, void (*release)(),
        ReadCapture read, WaitCaptureSignal waitSignal)
    {
        std::mutex mutex;
        std::condition_variable changed;
        bool playing = false;
        CrossfadeTransport transport;
        auto connection = transport.PlaybackEvent.Subscribe([&](auto state, auto) {
            if (state == musik::core::audio::PlaybackState::Playing) {
                std::lock_guard lock(mutex);
                playing = true;
                changed.notify_one();
            }
        });
        transport.Start(first.string(), {}, ITransport::StartMode::Immediate);
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return playing; });
        }
        transport.PrepareNextTrack(stalledSource, {});
        /* hold the next decoder in open until the active output has rendered
        more of the current track, then fail that open and check playback continues. */
        const bool opening = wait(CaptureEvent::SourceOpening, Observation::Await);
        const auto currentTrack = [](const CapturedFrame& frame) { return frame.left > 0.05f; };
        const bool advancedWhileOpening = opening && waitSignal(read(nullptr, 0), currentTrack);
        release();
        if (!advancedWhileOpening) {
            std::fputs("Active output stalled while preparing the next source\n", stderr);
            return false;
        }
        if (!wait(CaptureEvent::SourceReleased, Observation::Await)) {
            std::fputs("Failed prepared source did not finish cleanup\n", stderr);
            return false;
        }
        if (transport.GetPlaybackState() != musik::core::audio::PlaybackState::Playing || transport.Uri() != first.string()) {
            std::fputs("Failure preparing the next crossfade source stopped the active track\n", stderr);
            return false;
        }
        const auto before = read(nullptr, 0);
        const bool continued = waitSignal(before, currentTrack);
        transport.Destroy();
        return continued && Output::InstanceCount() == 0;
    }

    bool seekWhileDraining(const std::filesystem::path& file, ReadCapture read,
        HoldCompletion hold, WaitCapture wait)
    {
        constexpr double seconds = 0.025;
        if (!writeWave(file, sampleRate / 10, ramp)) {
            return false;
        }
        GaplessTransport transport;
        std::mutex mutex;
        std::condition_variable changed;
        bool decodedEof = false;
        auto connection = transport.StreamEvent.Subscribe([&](auto state, const std::string&, auto) {
            if (state == musik::core::audio::StreamState::AlmostDone) {
                std::lock_guard lock(mutex);
                decodedEof = true;
                changed.notify_all();
            }
        });
        hold(true);
        transport.Start(file.string(), {}, ITransport::StartMode::Immediate);
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return decodedEof; });
        }
        if (!wait(CaptureEvent::HeldCompletion, Observation::Await)) {
            hold(false);
            std::fputs("Short track did not retain output at decoded EOF\n", stderr);
            return false;
        }
        const auto before = read(nullptr, 0);
        transport.SetPosition(seconds);
        if (!wait(CaptureEvent::Stop, Observation::Await)) {
            hold(false);
            std::fputs("Accepted seek during AlmostDone never flushed output\n", stderr);
            return false;
        }
        hold(false);
        if (!wait(CaptureEvent::Resumed, Observation::Await)) {
            std::fputs("Seek during AlmostDone never resumed PCM\n", stderr);
            return false;
        }
        std::vector<CapturedFrame> frames(read(nullptr, 0));
        read(frames.data(), frames.size());
        const auto expected = ramp(static_cast<size_t>(seconds * sampleRate));
        const bool correct = frames.size() > before &&
            std::abs(frames[before].left - static_cast<float>(expected[0]) / pcmScale) < sampleTolerance &&
            std::abs(frames[before].right - static_cast<float>(expected[1]) / pcmScale) < sampleTolerance;
        transport.Destroy();
        if (!correct) {
            std::fputs("Seek during AlmostDone returned stale PCM\n", stderr);
        }
        return correct;
    }

    /* a seek after prefetch reached EOF must restart both the decoder and
    the stream pool, including when the requested position is fractional. */
    bool seekAfterEof(const std::filesystem::path& file) {
        constexpr double seconds = 0.5;
        const auto correctFirstFrame = [](audio::Buffer& buffer) {
            const auto expected = ramp(sampleRate / 2);
            return buffer.Samples() >= 2 &&
                std::abs(buffer.BufferPointer()[0] - static_cast<float>(expected[0]) / pcmScale) < sampleTolerance &&
                std::abs(buffer.BufferPointer()[1] - static_cast<float>(expected[1]) / pcmScale) < sampleTolerance;
        };

        /* small slices leave part of FFmpeg's decoded block unconsumed, so
        seeking must discard scratch PCM even before either layer reaches EOF. */
        {
            auto buffered = Stream::Create(257, 0.05);
            mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
            if (!buffered->OpenDecoder(file.string(), nullptr) || !buffered->GetInitialFormat(format) ||
                format.sample_rate != sampleRate || format.channels != 2 || !buffered->Prebuffer() || buffered->Eof() ||
                buffered->SetPosition(seconds) != seconds)
            {
                std::fputs("Could not seek a stream with prefetched decoder PCM\n", stderr);
                return false;
            }
            auto* buffer = buffered->GetNextProcessedOutputBuffer();
            if (!buffer) {
                std::fputs("Seeking before EOF did not return PCM\n", stderr);
                return false;
            }
            const bool correct = correctFirstFrame(*buffer);
            buffered->RecycleBuffer(buffer);
            if (!correct) {
                std::fputs("Seeking before EOF returned stale or nonfractional PCM\n", stderr);
                return false;
            }
        }

        auto stream = Stream::Create();
        if (!stream->OpenStream(file.string(), nullptr)) {
            return false;
        }
        while (auto* buffer = stream->GetNextProcessedOutputBuffer()) {
            stream->RecycleBuffer(buffer);
        }
        if (!stream->Eof() || stream->SetPosition(seconds) != seconds) {
            std::fputs("Could not seek a stream after decoder EOF\n", stderr);
            return false;
        }
        auto* buffer = stream->GetNextProcessedOutputBuffer();
        if (!buffer) {
            std::fputs("Seeking after decoder EOF did not return PCM\n", stderr);
            return false;
        }
        const bool correct = correctFirstFrame(*buffer);
        stream->RecycleBuffer(buffer);
        if (!correct) {
            std::fputs("Seeking after EOF returned stale or nonfractional PCM\n", stderr);
        }
        return correct;
    }

    bool concurrentInterrupt(WaitCapture wait, void (*hold)(bool)) {
        auto stream = Stream::Create();
        std::thread loader([&] {
            stream->OpenStream(stalledSource, nullptr);
        });
        wait(CaptureEvent::SourceOpening, Observation::Await);

        /* keep cancellation pending inside the provider as other callers
        arrive. each must observe delivery as soon as `Interrupt()` returns. */
        hold(true);
        std::thread worker([&] {
            stream->Interrupt();
        });
        wait(CaptureEvent::HeldSourceInterrupt, Observation::Await);

        std::array<std::future<bool>, 3> callers;
        std::latch ready { std::ssize(callers) };
        for (auto& caller : callers) {
            caller = std::async(std::launch::async, [&] {
                ready.count_down();
                stream->Interrupt();
                return wait(CaptureEvent::SourceInterrupted, Observation::Current);
            });
        }
        ready.wait();
        hold(false);
        worker.join();
        loader.join();
        for (auto& caller : callers) {
            if (!caller.get()) {
                std::fputs("Concurrent Interrupt returned before the source received cancellation\n", stderr);
                return false;
            }
        }
        return true;
    }

    bool cancelSourceOpen(WaitCapture wait, void (*release)()) {
        auto stream = Stream::Create();
        bool opened = false;
        std::thread loader([&] { opened = stream->OpenStream(stalledSource, nullptr); });
        const bool opening = wait(CaptureEvent::SourceOpening, Observation::Await);
        if (opening) {
            stream->Interrupt();
        }
        release();
        loader.join();

        if (!opening || opened || !wait(CaptureEvent::SourceInterrupted, Observation::Current)) {
            std::fputs("Cancellation did not reach the source published after Interrupt\n", stderr);
            return false;
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "partial_media_create") {
        FatalScope fatal;
        CoreRuntime runtime;
        return Stream::Create()->OpenStream(stalledDecoderInput, nullptr) ? 0 : 1;
    }
    if (argc != 4) {
        return 1;
    }

    const std::string_view mode(argv[1]);
    const bool formatChange = mode == "crossfade_format_change";
    const bool customFade = mode == "crossfade_custom";
    const bool invalidFade = mode == "crossfade_invalid";
    const bool crossfade = mode == "crossfade" || customFade || invalidFade || formatChange;
    const bool stress = mode == "teardown" || mode == "seek" || mode == "completion" ||
        mode == "replace_next";
    const bool benchmark = mode == "benchmark";
    const bool seekEof = mode == "seek_eof";
    const bool seekTail = mode == "seek_tail";
    const bool shortPaused = mode == "paused_short_runtime";
    const bool pausedFade = mode == "paused_crossfade" || mode == "paused_runtime" || shortPaused;
    const bool sourceOpen = mode == "cancel_open" || mode == "concurrent_interrupt";
    const bool outputFailure = mode == "output_queue_failure" || mode == "output_callback_failure";
    const bool controlFailure = mode == "gapless_control_failure" || mode == "crossfade_control_failure" ||
        mode == "uri_control_failure";
    const bool manualGapless = mode == "replace_playing_gapless" || mode == "replace_paused_gapless";
    const bool pausedReplacement = mode == "replace_paused_crossfade" || mode == "replace_stopped_crossfade" ||
        mode == "replace_failed_crossfade";
    const bool pausedSeek = mode == "seek_paused_crossfade";
    const bool blockedControl = mode == "blocked_control";
    const bool retiredFade = mode == "retired_crossfade";
    const bool failedNextFade = mode == "failed_next_crossfade" || mode == "slow_skip";
    const bool outgoingInput = mode == "late_outgoing" || mode == "failed_outgoing" ||
        mode == "outgoing_seek" || mode == "replaced_write" || mode == "overlapping_write";
    const bool readAhead = mode == "read_ahead" || mode == "read_ahead_sustained" ||
        mode == "read_ahead_seek" || mode == "read_ahead_failure";
    const bool stalledPlayback = readAhead || mode == "stalled_seek" || mode == "stalled_stop" ||
        mode == "stalled_failure";
    if (!stalledPlayback && !outgoingInput && !manualGapless && !crossfade && mode != "gapless" && mode != "decoder_contract" && mode != "decoder_drain" &&
        !seekEof && !seekTail && !stress && !benchmark && !pausedFade && !sourceOpen && !outputFailure && !retiredFade && !failedNextFade &&
        !controlFailure && !blockedControl && !pausedReplacement && !pausedSeek)
    {
        return 1;
    }

    const auto pluginPath = std::filesystem::canonical(argv[0]).parent_path() / "plugins" / argv[2];
    const std::unique_ptr<void, decltype(&closeModule)> module { openModule(pluginPath), closeModule };
    if (!module) {
        std::fprintf(stderr, "Could not load capture output: %s\n", pluginPath.string().c_str());
        return 1;
    }
    const auto read = moduleSymbol<ReadCapture>(module.get(), "ReadPcmCapture");
    if (!read) {
        std::fputs("Could not find PCM capture reader\n", stderr);
        return 1;
    }

    const auto window = moduleSymbol<SetCaptureWindow>(module.get(), "SetPcmCaptureWindow");
    if (!window) {
        return 1;
    }
    if (pausedReplacement || pausedSeek || retiredFade || (crossfade && !formatChange)) {
        window(2, outgoingSignal);
    }
    else if (pausedFade) {
        window(shortPaused ? 0 : 2, shortPaused ? outgoingSignal : overlapSignal);
    }

    if (mode == "uri_control_failure") {
        const auto inject = moduleSymbol<SetControlFailure>(module.get(), "SetPcmControlFailure");
        return inject && checkUriControls(inject) ? 0 : 1;
    }
    if (stalledPlayback) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        if (mode == "read_ahead_failure") {
            const auto release = moduleSymbol<void (*)()>(module.get(), "ReleasePcmSourceOpen");
            return wait && release && checkReadAheadFailure(wait, release) ? 0 : 1;
        }
        if (readAhead) {
            const auto frames = moduleSymbol<WaitCaptureFrames>(module.get(), "WaitPcmCaptureFrames");
            if (!wait || !frames) {
                return 1;
            }
            if (mode == "read_ahead") {
                return checkReadAhead(window, wait, frames, read) ? 0 : 1;
            }
            return checkSustainedReadAhead(mode == "read_ahead_seek", window, wait, frames, read) ? 0 : 1;
        }
        if (mode == "stalled_seek") {
            return wait && checkStalledSeek(wait) ? 0 : 1;
        }
        if (mode == "stalled_failure") {
            const auto fail = moduleSymbol<void (*)()>(module.get(), "FailPcmCompletion");
            return wait && fail && checkStalledPlayback(wait, fail) ? 0 : 1;
        }
        return wait && checkStalledPlayback(wait, nullptr) ? 0 : 1;
    }
    if (mode == "decoder_drain") {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto hold = moduleSymbol<HoldCompletion>(module.get(), "HoldPcmCompletion");
        return wait && hold && drainInterruptedDecoder(wait, hold) ? 0 : 1;
    }
    if (mode == "decoder_contract") {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        return wait && checkDecoderPlayback(argv[3], read, wait) ? 0 : 1;
    }
    const auto first = std::filesystem::path(argv[3]) / "first.wav";
    const auto second = std::filesystem::path(argv[3]) / "second.wav";
    const bool longTracks = manualGapless || crossfade || retiredFade || failedNextFade || pausedReplacement || pausedSeek ||
        (pausedFade && !shortPaused);
    if (!stress && !sourceOpen && !outputFailure && !prepareMedia(first, second, longTracks, manualGapless || pausedReplacement)) {
        std::fputs("Could not generate the PCM fixtures\n", stderr);
        return 1;
    }

    if (formatChange && !writeWave(second, crossfadeLength, [](auto) {
            return std::array<int16_t, 1> { -signalLevel };
        })) {
        return 1;
    }


    CoreRuntime runtime;
    if (api::ReadOutputConfiguration(runtime.Engine()).selectedDriver != driver) {
        std::fputs("Capture output was not selected\n", stderr);
        return 1;
    }

    if (mode == "slow_skip") {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto audible = moduleSymbol<WaitCaptureFrames>(module.get(), "WaitAudiblePcmFrames");
        return wait && audible && checkSlowSkip(first, wait, read, audible) ? 0 : 1;
    }
    if (outgoingInput) {
        const auto wait = moduleSymbol<WaitCaptureFrames>(module.get(), "WaitAudiblePcmFrames");
        return wait && checkOutgoingInput(mode, wait, read, module.get()) ? 0 : 1;
    }
    if (controlFailure) {
        const auto inject = moduleSymbol<SetControlFailure>(module.get(), "SetPcmControlFailure");
        const bool crossfadeControls = mode == "crossfade_control_failure";
        if (crossfadeControls && (!checkCrossfadeOpenIntent(first, ITransport::StartMode::Immediate) ||
            !checkCrossfadeOpenIntent(first, ITransport::StartMode::Wait)))
        {
            std::fputs("Decoder readiness changed the requested playback state\n", stderr);
            return 1;
        }
        /* the capture device runs faster than real time. keep the last buffer
        queued so playback cannot finish before the test issues pause. */
        window(1, nullptr);
        return inject && checkDeviceControls(first, crossfadeControls, runtime, inject) ? 0 : 1;
    }
    if (manualGapless) {
        const auto waitSignal = moduleSymbol<WaitCaptureSignal>(module.get(), "WaitPcmCaptureSignal");
        GaplessTransport transport;
        const char* server = std::getenv("MUSIKCORE_PCM_TEST_SERVER");
        const auto uri = [server](const std::filesystem::path& path) {
            return server ? std::string(server) + "/" + path.filename().string() : path.string();
        };
        transport.Start(uri(first), {}, ITransport::StartMode::Immediate);
        if (!waitSignal || !waitSignal(0, outgoingSignal)) {
            std::fputs("Missing outgoing PCM before gapless replacement\n", stderr);
            return 1;
        }
        transport.PrepareNextTrack(uri(first), {});
        if (mode == "replace_paused_gapless" && transport.Pause() != MC_OK) return 1;
        const auto before = read(nullptr, 0);
        transport.Start(uri(second), {}, ITransport::StartMode::Immediate);
        const auto after = read(nullptr, 0);
        if (server) {
            std::puts("replacement requested");
            std::fflush(stdout);
            if (!waitSignal(before, [](const CapturedFrame& frame) { return frame.right > 0.05f; })) {
                std::fputs("Missing incoming PCM before HTTP refill\n", stderr);
                return 1;
            }
            std::puts("replacement audible");
            std::fflush(stdout);
        }
        if (!waitSignal(before, replacementMarker)) {
            std::fputs("Gapless replacement PCM never reached its polarity marker\n", stderr);
            return 1;
        }
        std::vector<CapturedFrame> frames(read(nullptr, 0));
        read(frames.data(), frames.size());
        const auto boundary = mode == "replace_paused_gapless" ? before : after;
        const auto begin = frames.begin() + boundary;
        const bool stale = std::any_of(begin, frames.end(), [](const auto& f) { return std::abs(f.left) > 0.001f; });
        const bool audible = std::any_of(begin, frames.end(), [](const auto& f) { return f.right > 0.05f; });
        const auto onset = std::find_if(frames.begin() + before, frames.end(),
            [](const auto& frame) { return frame.right != 0.0f; });
        const float expected = static_cast<float>(signalLevel) / pcmScale;
        if (onset == frames.end() || std::abs(onset->right - expected) > sampleTolerance) {
            std::fputs("Replacement onset differs from the source PCM\n", stderr);
            return 1;
        }
        const auto marker = std::find_if(onset, frames.end(), replacementMarker);
        if (static_cast<size_t>(marker - onset) != replacementPassageFrames ||
            marker == frames.end() || std::abs(marker->right + expected) > sampleTolerance ||
            std::any_of(onset, marker, [expected](const auto& frame) {
                return frame.underrun || std::abs(frame.right - expected) > sampleTolerance;
            }))
        {
            std::fputs("Missing or altered replacement PCM after onset\n", stderr);
            return 1;
        }
        if (stale || !audible) std::fputs("Unexpected PCM after manual track replacement\n", stderr);
        return audible && !stale ? 0 : 1;
    }
    if (pausedReplacement) {
        const auto signal = moduleSymbol<WaitCaptureSignal>(module.get(), "WaitPcmCaptureSignal");
        auto action = PausedReplacement::Direct;
        if (mode == "replace_stopped_crossfade") {
            action = PausedReplacement::Stop;
        }
        else if (mode == "replace_failed_crossfade") {
            action = PausedReplacement::FailedOpen;
        }
        return signal && replacePausedCrossfade(first, second, action, read, signal, window) ? 0 : 1;
    }
    if (pausedSeek) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto signal = moduleSymbol<WaitCaptureSignal>(module.get(), "WaitPcmCaptureSignal");
        return wait && signal && seekPausedCrossfade(first, second, read, wait, signal, window) ? 0 : 1;
    }
    if (blockedControl) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto gate = moduleSymbol<void (*)()>(module.get(), "GateRetiredPcmQueue");
        return wait && gate && stopBlockedControl(first, wait, gate) ? 0 : 1;
    }
    if (seekEof) {
        return seekAfterEof(first) ? 0 : 1;
    }
    if (seekTail) {
        const auto hold = moduleSymbol<HoldCompletion>(module.get(), "HoldPcmCompletion");
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        return hold && wait && seekWhileDraining(first, read, hold, wait) ? 0 : 1;
    }

    if (benchmark) {
        const auto store = moduleSymbol<StoreCapture>(module.get(), "StorePcmCapture");
        const auto waitFrames = moduleSymbol<WaitCaptureFrames>(module.get(), "WaitPcmCaptureFrames");
        const auto audible = moduleSymbol<CountCapture>(module.get(), "AudiblePcmCapture");
        return store && waitFrames && audible && benchmarkPlayback(first, second, store, waitFrames, audible) ? 0 : 1;
    }

    if (failedNextFade) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto release = moduleSymbol<void (*)()>(module.get(), "ReleasePcmSourceOpen");
        const auto signal = moduleSymbol<WaitCaptureSignal>(module.get(), "WaitPcmCaptureSignal");
        return wait && release && signal && failPreparedCrossfade(first, wait, release, read, signal) ? 0 : 1;
    }

    if (retiredFade) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto gate = moduleSymbol<void (*)()>(module.get(), "GateRetiredPcmQueue");
        return wait && gate && destroyBlockedRetiredCrossfade(first, second, wait, gate, runtime, window) ? 0 : 1;
    }

    if (pausedFade) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        const auto setFailure = moduleSymbol<SetControlFailure>(module.get(), "SetPcmControlFailure");
        return wait && setFailure &&
            destroyPausedCrossfade(first, second, wait, setFailure, runtime, mode != "paused_crossfade", shortPaused) ? 0 : 1;
    }

    if (outputFailure) {
        return failOutput(first, mode == "output_callback_failure") ? 0 : 1;
    }

    if (sourceOpen) {
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        if (mode == "concurrent_interrupt") {
            const auto hold = moduleSymbol<void (*)(bool)>(module.get(), "HoldPcmSourceInterrupt");
            return wait && hold && concurrentInterrupt(wait, hold) ? 0 : 1;
        }
        const auto release = moduleSymbol<void (*)()>(module.get(), "ReleasePcmSourceOpen");
        return wait && release && cancelSourceOpen(wait, release) ? 0 : 1;
    }

    if (stress) {
        if (mode == "completion") {
            return stopDuringNotification(first) ? 0 : 1;
        }
        const auto hold = moduleSymbol<HoldCompletion>(module.get(), "HoldPcmCompletion");
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        if (mode == "replace_next") {
            const auto frames = moduleSymbol<WaitCaptureFrames>(module.get(), "WaitPcmCaptureFrames");
            return hold && wait && frames && replacePreparedTrack(argv[3], read, hold, wait, frames) ? 0 : 1;
        }
        const auto outstanding = moduleSymbol<CountCapture>(module.get(), "OutstandingPcmCapture");
        return hold && wait && outstanding && stressPlayback(module.get(), mode, first, read, hold, wait, outstanding) ? 0 : 1;
    }

    std::array<float, MC_VISUALIZER_SPECTRUM_BINS> spectrum {};
    uint32_t spectrumRate = 0;
    if (!crossfade && (mc_visualizer_read_spectrum(runtime.Engine().Get(), spectrum.data(), spectrum.size(), &spectrumRate) != MC_ERROR_NOT_FOUND ||
        mc_visualizer_set_spectrum_enabled(runtime.Engine().Get(), true) != MC_OK || mc_visualizer_show(runtime.Engine().Get(), 0) != MC_OK))
    {
        std::fputs("Could not initialize the capture visualizer and spectrum meter\n", stderr);
        return 1;
    }

    bool played;
    if (crossfade) {
        BufferedCrossfadeTransport transport(second, formatChange ? nullptr : window, nullptr);
        if (customFade || invalidFade) {
            api::Settings settings { MC_SETTINGS_APPLICATION };
            settings.SetInt(MC_SETTING_KEY_CROSSFADE_DURATION_MS, customFade ? 750 : 0);
        }
        played = play(transport, first, second, read, [&] {
            if (!formatChange) {
                const auto signal = moduleSymbol<WaitCaptureSignal>(module.get(), "WaitPcmCaptureSignal");
                if (!signal || !signal(0, incomingFullGain)) {
                    std::fputs("Crossfade did not reach the incoming solo passage\n", stderr);
                    return false;
                }
                window(0, nullptr);
            }
            return true;
        });
        const auto wait = moduleSymbol<WaitCapture>(module.get(), "WaitPcmCapture");
        if (!wait || wait(CaptureEvent::SecondPrepared, Observation::Current)) {
            std::fputs("Crossfade opened a second device stream\n", stderr);
            return 1;
        }
    }
    else {
        GaplessTransport transport;
        const auto waitSpectrum = moduleSymbol<void (*)()>(module.get(), "WaitForCapturedSpectrum");
        if (!waitSpectrum) {
            return 1;
        }
        /* keep audio on the device until the visualization worker delivers a
        full FFT window. stopping playback can discard pending visual frames. */
        window(2, nullptr);
        played = play(transport, first, second, read, [&] {
            waitSpectrum();
            window(0, nullptr);
            return true;
        });
    }
    if (!played) {
        return 1;
    }

    if (!crossfade) {
        const bool valid = mc_visualizer_read_spectrum(runtime.Engine().Get(), spectrum.data(), spectrum.size(), &spectrumRate) == MC_OK &&
            spectrumRate == sampleRate && std::any_of(spectrum.begin(), spectrum.end(), [](float value) { return value > 0; }) &&
            std::all_of(spectrum.begin(), spectrum.end(), [](float value) { return value >= 0 && value <= 80; });
        if (mc_visualizer_set_spectrum_enabled(runtime.Engine().Get(), false) != MC_OK || !valid ||
            mc_visualizer_read_spectrum(runtime.Engine().Get(), spectrum.data(), spectrum.size(), &spectrumRate) != MC_ERROR_NOT_FOUND)
        {
            std::fputs("Expected a captured spectrum from the headless playback stream\n", stderr);
            return 1;
        }
    }
    std::vector<CapturedFrame> frames(read(nullptr, 0));
    read(frames.data(), frames.size());
    if (formatChange) {
        const auto outgoing = std::count_if(frames.begin(), frames.end(), [](const auto& frame) {
            return frame.left > 0 && frame.right == 0;
        });
        const auto incoming = std::count_if(frames.begin(), frames.end(), [](const auto& frame) {
            return frame.left < 0 && frame.left == frame.right;
        });
        if (outgoing + 2 < crossfadeLength || incoming + 2 < crossfadeLength) {
            std::fprintf(stderr, "Format change truncated audio: %td stereo and %td mono frames\n", outgoing, incoming);
            return 1;
        }
        return 0;
    }
    return (crossfade ? checkCrossfade(frames, customFade ? 0.75 : 1.5) : checkGapless(frames)) ? 0 : 1;
}
