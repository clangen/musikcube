#include <musikcore/musikcore.hpp>

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: engine_cpp PLUGIN_DIRECTORY\n";
        return 1;
    }

    try {
        namespace api = musik::core::api;

        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.plugin_directory = argv[1];
        options.flags = MC_CONTEXT_START_LOCAL;

        /* the default context starts all services, including the indexer and playback. */
        mc_result result = MC_ERROR_INTERNAL;

        api::Context context(options);
        auto library = context.GetLibrary();
        auto playback = context.GetPlayback();

        if (!library) {
            std::cerr << "Local music library unavailable.\n";
            return 1;
        }

        if (const auto queue = playback.Queue()) {
            std::cout << "Queued tracks: " << queue->Size() << '\n';
        }

        const auto request = library->QueryTracks(
            context, {},
            [&](mc_result status, api::TrackPage page, std::string_view error) {
                result = status;

                if (status != MC_OK) {
                    std::cerr << error << '\n';
                    return;
                }

                std::cout << "Library tracks: " << page.Total() << " (showing " << page.Size() << ")\n";

                for (size_t row = 0; row < page.Size(); ++row) {
                    std::cout << page.Track(row).Title() << '\n';
                }
            });

        /* `Wait()` delivers the callback, which supplies the query result. */
        const auto waited = context.Wait(request);
        const auto stopped = context.Shutdown();

        return waited == MC_OK && result == MC_OK && stopped == MC_OK ? 0 : 1;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
