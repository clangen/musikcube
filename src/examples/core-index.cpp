#include "wakeup.h"

#include <musikcore/indexer.hpp>

#include <iostream>

namespace api = musik::core::api;

struct Scan {
    bool finished = false;
    bool cancelled = false;
};

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: index_cpp PLUGIN_DIRECTORY MUSIC_DIRECTORY\n";
        return 1;
    }

    try {
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_INDEXER;
        options.wakeup = wake_main_thread;
        options.flags = MC_CONTEXT_START_LOCAL;
        options.plugin_directory = argv[1];

        Scan scan;
        api::Context context(options);
        api::Indexer indexer(context);

        /* adding a directory keeps it in the local library's list of scan locations. */
        auto status = indexer.AddPath(argv[2]);
        if (status != MC_OK) {
            throw api::Error(status);
        }

        /* subscribe first so even a short scan can report its final result. */
        auto listener = indexer.RegisterListener([&scan](const mc_indexer_event& notification) {
            if (notification.type == MC_INDEXER_FINISHED) {
                std::cout << "Scan finished. Items scanned: " << notification.payload.updates << '\n';
                scan.finished = true;
            }
            else if (notification.type == MC_INDEXER_CANCELLED) {
                std::cerr << "Scan cancelled.\n";
                scan.cancelled = true;
            }
        });

        status = indexer.Schedule(MC_INDEXER_SCAN_LOCAL);
        if (status != MC_OK) {
            throw api::Error(status);
        }

        while (!scan.finished && !scan.cancelled) {
            wait_for_work();
            status = context.Dispatch();

            if (status != MC_OK) {
                throw api::Error(status);
            }
        }

        return scan.cancelled ? 1 : 0;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
