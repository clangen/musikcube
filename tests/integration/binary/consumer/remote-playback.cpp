#include <musikcore/musikcore.hpp>
#include "../../../support/check.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    using namespace musik::core::api;

    /* repeat the one-second fixture so playback lasts through the process deadline. */
    constexpr size_t queueLength = 30;

    TrackList findTrack(Context& context) {
        TrackList tracks;
        const auto request = context.OpenTrackSearch(
            TrackSearch { { "Morning Light" } }, [&](mc_result result, TrackList found, std::string_view) {
                if (result == MC_OK) {
                    tracks = std::move(found);
                }
            });
        if (context.Wait(request) != MC_OK || tracks.Size() != 1) {
            throw std::runtime_error("Expected one Morning Light track");
        }
        return tracks;
    }

    bool playing(Playback& playback, int64_t id) {
        const auto state = playback.State();
        const auto track = playback.CurrentTrack();
        const auto queue = playback.Queue();
        return state && state->transport_state == MC_PLAYBACK_PLAYING && state->volume == 0.25 && track &&
            track->Id() == id && queue && queue->Size() == queueLength && queue->Tracks().Id(0) == id;
    }

    bool serve(const char* plugins) {
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLAYBACK;
        options.flags = MC_CONTEXT_START_LOCAL;
        options.plugin_directory = plugins;
        Context context(options);
        auto playback = context.GetPlayback();
        const auto track = findTrack(context);
        if (!TEST_CHECK(playback.SetVolume(0.75) == MC_OK)) {
            return false;
        }

        /* keep serving until both controllers have observed their changes and exited. */
        bool finished = false;
        bool observed = false;
        std::thread input([&] {
            std::cin.get();
            if (!TEST_CHECK(context.PostAsync([&] {
                    finished = true;
                }) == MC_OK))
            {
                std::abort();
            }
        });
        std::cout << "ready" << std::endl;
        while (!finished) {
            if (!TEST_CHECK(context.WaitAndDispatch() == MC_OK)) {
                std::abort();
            }
            observed = observed || playing(playback, track.Id(0));
        }
        input.join();
        const auto state = playback.State();
        const auto queue = playback.Queue();
        return TEST_CHECK(observed) && TEST_CHECK(state && state->transport_state == MC_PLAYBACK_STOPPED) &&
            TEST_CHECK(queue && !queue->Size());
    }

    bool control(const char* port) {
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        Context context(options);
        mc_remote_session_options endpoint = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        endpoint.host = "127.0.0.1";
        endpoint.websocket_port = static_cast<uint16_t>(std::stoi(port));
        endpoint.password = std::getenv("MUSIKCORE_REMOTE_PASSWORD");
        RemoteSession session(endpoint);
        mc_result connected = MC_ERROR_INTERNAL;
        const auto request = session.Connect(context, [&](mc_result status, mc_remote_state, std::string_view) {
            connected = status;
        });
        if (!TEST_CHECK(context.Wait(request) == MC_OK && connected == MC_OK)) {
            return false;
        }

        auto library = session.OpenLibrary();
        context.SetLibrary(library);
        if (!TEST_CHECK(context.ConfigurePlaybackDestination(library) == MC_OK)) {
            return false;
        }
        auto playback = context.GetPlayback();
        const auto wait = [&](auto condition) {
            while (!condition()) {
                if (!TEST_CHECK(playback.Status().availability != MC_PLAYBACK_UNAVAILABLE) ||
                    !TEST_CHECK(context.WaitAndDispatch() == MC_OK))
                {
                    return false;
                }
            }
            return true;
        };
        const auto track = findTrack(context);
        const std::vector<int64_t> ids(queueLength, track.Id(0));
        auto selection = library.MakeTrackList(ids.data(), ids.size());
        if (!wait([&] {
                return playback.Status().availability == MC_PLAYBACK_READY;
            }))
        {
            return false;
        }

        /* the C controller changed the server volume before disconnecting. */
        const auto initial = playback.State();
        if (!TEST_CHECK(initial && initial->volume == 0.25) || !TEST_CHECK(playback.Play(selection, 0) == MC_OK) ||
            !wait([&] {
                return playing(playback, track.Id(0));
            }) ||
            !TEST_CHECK(playback.Control(MC_PLAYBACK_STOP) == MC_OK) || !wait([&] {
                const auto state = playback.State();
                return state && state->transport_state == MC_PLAYBACK_STOPPED;
            }))
        {
            return false;
        }

        const auto stopped = playback.Queue();
        return TEST_CHECK(stopped && stopped->Size() == queueLength) && TEST_CHECK(playback.ClearQueue() == MC_OK) &&
            wait([&] {
                const auto queue = playback.Queue();
                return queue && !queue->Size();
            });
    }
}

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--serve") {
            return serve(argv[2]) ? 0 : 1;
        }
        return argc == 2 && control(argv[1]) ? 0 : 1;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
