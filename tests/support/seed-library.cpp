#include <musikcore/musikcore.hpp>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace {
    using namespace musik::core::api;

    bool seed(const char* media, int64_t expected, std::string_view action) {
        std::optional<mc_result> scanResult;
        mc_result result = MC_ERROR_INTERNAL;
        size_t count = 0;
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        /* indexing adds Library and Plugins without constructing a playback
        engine; every media fixture exercises this independent service path. */
        options.services = MC_SERVICE_INDEXER;
        Context context(options);
        auto library = context.GetDefaultLocalLibrary();

        /* each fixture starts with a fresh library. `AddIndexerPath()` queues
        its scan, so scheduling another can run the analyzers twice. */
        if (!library.IndexerPaths(context).empty()) {
            std::fputs("Expected a fresh fixture library\n", stderr);
            return false;
        }
        auto listener = library.RegisterIndexerListener(context, [&](const mc_indexer_event& event) {
            if (event.type == MC_INDEXER_FINISHED) {
                scanResult = MC_OK;
            }
            else if (event.type == MC_INDEXER_CANCELLED) {
                scanResult = MC_ERROR_CANCELLED;
            }
            else if (event.type == MC_INDEXER_FAILED) {
                scanResult = event.payload.result;
            }
        });
        if (library.AddIndexerPath(context, media) != MC_OK) {
            return false;
        }
        if (!action.empty()) {
            /* the parent releases this read only after the plugin is blocked
            inside open, so cancellation is tested at the real I/O boundary. */
            if (std::getchar() == EOF) {
                return false;
            }
            if (action == "shutdown") {
                return context.Close() == MC_OK;
            }
            if (action != "cancel" || library.CancelScan(context) != MC_OK) {
                return false;
            }
            std::puts("cancel-sent");
            std::fflush(stdout);
        }

        while (!scanResult) {
            if (context.WaitAndDispatch() != MC_OK) {
                return false;
            }
        }
        if (action == "cancel") {
            return *scanResult == MC_ERROR_CANCELLED && context.Close() == MC_OK;
        }
        if (*scanResult != MC_OK) {
            std::fprintf(stderr, "Fixture scan failed (%d)\n", *scanResult);
            return false;
        }

        /* verify the committed tracks through the public search API. */
        const auto search = library.OpenTrackSearch(context, TrackSearch {},
            [&](mc_result status, TrackList tracks, std::string_view) {
                result = status;
                count = tracks.Size();
            });
        if (context.Wait(search) != MC_OK || result != MC_OK) {
            std::fputs("Could not verify indexed tracks\n", stderr);
            return false;
        }
        if (count != static_cast<uint64_t>(expected)) {
            std::fprintf(stderr, "Expected %lld visible tracks, indexed %zu\n", static_cast<long long>(expected), count);
            return false;
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) {
        return 1;
    }

    const auto expected = std::strtoll(argv[2], nullptr, 10);
    if (expected < 0) {
        return 1;
    }

    try {
        return seed(argv[1], expected, argc == 4 ? argv[3] : "") ? 0 : 1;
    }
    catch (const Error& error) {
        std::fprintf(stderr, "Seeder failed: %s\n", error.what());
        return 1;
    }
}
