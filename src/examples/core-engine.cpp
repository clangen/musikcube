#include "wakeup.h"

#include <musikcore/musikcore.hpp>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        return 1;
    }

    try {
        namespace api = musik::core::api;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;

        options.wakeup = wake_main_thread;
        options.plugin_directory = argv[1];
        options.flags = MC_CONTEXT_START_LOCAL;

        /* the default context starts all services, including the indexer and playback. */
        bool done = false;
        mc_result result = MC_ERROR_INTERNAL;

        api::Context context(options);
        auto library = context.GetLibrary();
        auto playback = context.GetPlayback();
        if (!library || context.Services() != MC_SERVICE_ALL) {
            return 1;
        }
        library->QueryTracks(context, {}, [&](mc_result status, api::TrackPage page, std::string_view error) {
            done = true;
            result = status;
            if (status != MC_OK) {
                std::cerr << error << '\n';
            }
            for (size_t row = 0; row < page.Size(); ++row) {
                std::cout << page.Track(row).Title() << '\n';
            }
        });

        /* `Dispatch()` runs the query completion on this thread. */
        while (!done) {
            wait_for_work();
            if (context.Dispatch() != MC_OK) {
                break;
            }
        }

        /* pending callbacks can still use the captured variables during `Shutdown()`. */
        const auto stopped = context.Shutdown();
        return done && result == MC_OK && stopped == MC_OK ? 0 : 1;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
