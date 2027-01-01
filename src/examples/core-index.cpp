#include <musikcore/context.hpp>

#include <iostream>

namespace api = musik::core::api;

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: index_cpp PLUGIN_DIRECTORY MUSIC_DIRECTORY\n";
        return 1;
    }

    try {
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_INDEXER;
        options.plugin_directory = argv[1];

        mc_result outcome = MC_ERROR_INTERNAL;
        api::Context context(options);
        auto library = context.GetDefaultLocalLibrary();

        if (const auto added = library.AddIndexerPath(context, argv[2]); added != MC_OK) {
            throw api::Error(added);
        }

        /* a new path schedules a scan automatically. request our own result
        so this also scans a previously configured path. */
        const auto request = library.ScheduleScan(context, MC_INDEXER_SCAN_ALL,
            [&](mc_result result, std::string_view) { outcome = result; });

        if (const auto waited = context.Wait(request); waited != MC_OK) {
            throw api::Error(waited);
        }

        if (outcome != MC_OK) {
            throw api::Error(outcome);
        }

        std::cout << "Scan finished.\n";
        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
