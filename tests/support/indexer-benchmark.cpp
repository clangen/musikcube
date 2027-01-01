#include <musikcore/musikcore.hpp>

#include <cstdio>
#include <cstdlib>
#include <string_view>

int main(int argc, char** argv) {
    using namespace musik::core::api;
    if (argc != 4 || std::atoi(argv[3]) <= 0) {
        std::fputs("expected media directory, plugin directory, and fixture file count\n", stderr);
        return 1;
    }
    const auto expected = std::atoi(argv[3]);
    int scanned = -1;
    mc_result result = MC_ERROR_INTERNAL;
    auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_INDEXER;
    options.flags = MC_CONTEXT_ENABLE_LOGGING;
    options.plugin_directory = argv[2];
    try {
        Context context(options);
        auto library = context.GetDefaultLocalLibrary();
        auto listener = library.RegisterIndexerListener(context, [&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_FINISHED) {
                scanned = event.payload.updates;
            }
        });
        if (library.AddIndexerPath(context, argv[1]) != MC_OK) {
            return 1;
        }
        /* the path already exists on later runs. wait for this batch's request. */
        const auto scan = library.ScheduleScan(context, MC_INDEXER_SCAN_ALL,
            [&](mc_result status, std::string_view) { result = status; });
        if (context.Wait(scan) != MC_OK || result != MC_OK || scanned < expected) {
            std::fprintf(stderr, "scan incomplete: expected %d files, scanned %d, result %d\n",
                expected, scanned, result);
            return 1;
        }
        return context.Close() == MC_OK ? 0 : 1;
    }
    catch (const Error& error) {
        std::fprintf(stderr, "benchmark failed: %s\n", error.what());
    }
    return 1;
}
