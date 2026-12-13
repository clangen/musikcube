#include <musikcore/musikcore.hpp>
#include "host-wakeup.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>

namespace {
    struct Scan {
        int expectedFiles;
        int lastFinished = -1;
        bool finished = false;
        bool cancelled = false;

        static void MC_CALL OnEvent(void* data, mc_indexer_event_type event, int scanned) {
            auto& scan = *static_cast<Scan*>(data);
            if (event == MC_INDEXER_FINISHED) {
                /* startup can finish an empty scan before the fixture path is registered. */
                scan.lastFinished = scanned;
                if (scanned >= scan.expectedFiles) {
                    scan.finished = true;
                }
            }
            else if (event == MC_INDEXER_CANCELLED) {
                scan.cancelled = true;
            }
        }
    };
}

int main(int argc, char** argv) {
    using namespace musik::core::api;
    using namespace std::chrono;
    if (argc != 4 || std::atoi(argv[3]) <= 0) {
        std::fputs("expected media directory, plugin directory, and fixture file count\n", stderr);
        return 1;
    }
    Scan scan {
        .expectedFiles = std::atoi(argv[3]),
    };
    std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)>
        wake(test_host_event_create(), test_host_event_destroy);
    if (!wake) {
        return 1;
    }

    auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_INDEXER;
    options.flags = MC_CONTEXT_START_LOCAL | MC_CONTEXT_ENABLE_LOGGING;
    options.plugin_directory = argv[2];
    options.wakeup = test_host_event_signal;
    options.wakeup_user_data = wake.get();
    try {
        Context context(options);
        Indexer indexer(context);
        auto listener = indexer.RegisterListener([&](const mc_indexer_event& notification) {
            Scan::OnEvent(&scan, notification.type, notification.payload.updates);
        });
        if (indexer.AddPath(argv[1]) != MC_OK ||
            indexer.Schedule(MC_INDEXER_SCAN_LOCAL) != MC_OK)
        {
            return 1;
        }

        const auto deadline = steady_clock::now() + minutes(5);
        while (context.Dispatch() == MC_OK && !scan.cancelled) {
            if (scan.finished) {
                return context.Close() == MC_OK ? 0 : 1;
            }
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0 || !test_host_event_wait_for(wake.get(), static_cast<unsigned>(left))) {
                break;
            }
        }
        std::fprintf(stderr, "scan incomplete: expected %d files, last finish %d, cancelled %d\n",
            scan.expectedFiles, scan.lastFinished, scan.cancelled);
    }
    catch (const Error& error) {
        std::fprintf(stderr, "benchmark failed: %s\n", error.what());
    }
    return 1;
}
