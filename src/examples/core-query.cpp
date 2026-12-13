#include "wakeup.h"

#include <musikcore/musikcore.hpp>
#include <iostream>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: query LIBRARY_DIRECTORY [SOURCE_ID|none]\n";
        return 1;
    }

    try {
        namespace api = musik::core::api;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        /* read the existing library without starting playback or indexing. */
        options.services = MC_SERVICE_NONE;
        options.wakeup = wake_main_thread;
        bool done = false;
        mc_result result = MC_ERROR_INTERNAL;

        api::Context context(options);
        api::Library library(argv[1]);
        if (argc == 3) {
            const std::string selection(argv[2]);
            if (selection == "none") {
                library.SelectSources({});
            }
            else {
                size_t consumed = 0;
                const auto id = std::stoll(selection, &consumed);
                if (consumed != selection.size() || id < 0 || id > INT32_MAX) {
                    return 1;
                }
                library.SelectSources({ static_cast<int32_t>(id) });
            }
        }

        library.QueryTracks(context, {}, [&](mc_result status, api::TrackPage page, std::string_view error) {
            done = true;
            result = status;
            if (status != MC_OK) {
                std::cerr << error << '\n';
                return;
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

        /* `Shutdown()` can run a pending callback, so keep its variables alive until it returns. */
        const bool passed = done && result == MC_OK;
        context.Shutdown();
        return passed ? 0 : 1;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
