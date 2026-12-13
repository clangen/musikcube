#include "wakeup.h"

#include <musikcore/musikcore.hpp>
#include <iostream>

namespace api = musik::core::api;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: core-queue PLUGIN_DIRECTORY SEARCH_TEXT\n";
        return 1;
    }

    try {
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLAYBACK;
        options.wakeup = wake_main_thread;
        options.flags = MC_CONTEXT_START_LOCAL;
        options.plugin_directory = argv[1];

        bool done = false;
        mc_result status = MC_ERROR_INTERNAL;
        api::TrackList matches;

        api::Context context(options);

        api::TrackSearch search;
        search.filter.trackFilter = argv[2];

        context.OpenTrackSearch(search, [&](mc_result result, api::TrackList tracks, std::string_view error) {
            status = result;
            matches = std::move(tracks);
            if (!error.empty()) {
                std::cerr << error << '\n';
            }
            done = true;
        });

        /* `Dispatch()` runs the query completion on this thread. */
        while (!done) {
            wait_for_work();
            if (context.Dispatch() != MC_OK) {
                std::cerr << "Could not finish the library search.\n";
                return 1;
            }
        }
        if (status != MC_OK) {
            throw api::Error(status);
        }

        if (!matches.Size()) {
            std::cout << "No matching tracks.\n";
            return 0;
        }

        /* playing a search result replaces the queue. index zero starts its first song. */
        bool changed = false;
        auto playback = context.GetPlayback();
        auto playbackChanged = [&changed](const mc_playback_event&) {
            changed = true;
        };

        auto listener = playback.RegisterListener(playbackChanged,
            { MC_PLAYBACK_CHANGED_STATE, MC_PLAYBACK_CHANGED_STREAM });

        status = playback.Play(matches, 0);
        if (status != MC_OK) {
            throw api::Error(status);
        }
        std::cout << "Tracks queued: " << matches.Size() << '\n';

        /* keep the context alive until playback stops. read the state after a change. */
        for (;;) {
            wait_for_work();
            status = context.Dispatch();
            if (status != MC_OK) {
                throw api::Error(status);
            }
            if (!changed) {
                continue;
            }

            changed = false;
            const auto state = playback.State();
            if (!state || state->stream == MC_PLAYBACK_STREAM_OPEN_FAILED) {
                std::cerr << "Could not play the track.\n";
                return 1;
            }
            if (state->transport_state == MC_PLAYBACK_STOPPED) {
                return 0;
            }
        }
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
