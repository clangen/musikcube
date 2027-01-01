#include <musikcore/musikcore.hpp>

#include <charconv>
#include <iostream>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: query_cpp LIBRARY_DIRECTORY [SOURCE_ID|none]\n";
        return 1;
    }

    try {
        namespace api = musik::core::api;

        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        /* read the existing library without starting playback or indexing. */
        options.services = MC_SERVICE_NONE;

        mc_result result = MC_ERROR_INTERNAL;

        api::Context context(options);
        auto library = api::Library::OpenLocal(context, argv[1], api::LibraryAccess::ReadOnly);

        if (argc == 3) {
            const std::string_view selection(argv[2]);

            if (selection == "none") {
                library.SelectSources({});
            }
            else {
                int32_t id = 0;
                const auto end = selection.data() + selection.size();
                const auto parsed = std::from_chars(selection.data(), end, id);

                if (parsed.ec != std::errc {} || parsed.ptr != end || id < 0) {
                    std::cerr << "Expected a nonnegative source ID or none.\n";
                    return 1;
                }

                library.SelectSources({ id });
            }
        }

        const auto request = library.QueryTracks(
            context, {},
            [&](mc_result status, api::TrackPage page, std::string_view error) {
                result = status;

                if (status != MC_OK) {
                    std::cerr << error << '\n';
                    return;
                }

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
