#include <musikcore/api-impl/sdk/library-operation-submit.h>
#include <musikcore/api-impl/sdk/request.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/api-impl/library/ConfiguredLibraries.h>
#include <musikcore/message-queue.hpp>
#include <musikcore/indexer.h>
#include <musikcore/support/Common.h>
#include "../../support/check.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <future>

namespace {
    using namespace musik::core;
    namespace backend = library::backend;

    bool hasTrack(const library::Library::Shared& view, const std::string& text, int64_t& id) {
        auto options = mc_library_track_search MC_LIBRARY_TRACK_SEARCH_DEFAULT;
        options.options.filter.track_filter = { text.data(), text.size() };
        library::LibraryBackendResult result;
        if (library::ExecuteLibraryOperation(view, library::BackendRequest(MC_LIBRARY_OPERATION_TRACK_SEARCH, options), result) != MC_OK) {
            return false;
        }
        const auto& list = std::get<std::unique_ptr<mc_track_list>>(result);
        if (mc_track_list_get_count(list.get()) != 1) {
            return false;
        }
        id = mc_track_list_get_id(list.get(), 0);
        return id > 0;
    }

    bool hasArtwork(const library::Library::Shared& view, uint8_t expected) {
        const int64_t id = 1;
        library::LibraryBackendResult result;
        return library::ExecuteLibraryOperation(view, library::BackendRequest(MC_LIBRARY_OPERATION_READ_THUMBNAIL, id), result) == MC_OK &&
            std::get<std::vector<uint8_t>>(result) == std::vector<uint8_t> { expected };
    }
}

int checkConfiguredCatalogs(mc_context* context) {
    using namespace musik::core;
    backend::ConfiguredLibraries* registry = nullptr;
    if (!TEST_CHECK(backend::GetConfiguredLibraries(context, registry) == MC_OK && registry)) {
        return 1;
    }
    auto& libraries = *registry;
    const auto root = sdk::fs::pathFromUtf8(GetDataDirectory());
    const auto configure = [&](const char* key, const char* directory, bool index, bool source) {
        const auto path = root / directory;
        nlohmann::json options {
            { "directory", sdk::fs::pathToUtf8(path) },
            { "enable_indexer", index },
            { "scan_uris", { std::string("fixture://") + directory } },
            { "enabled_source_plugins", source
                ? nlohmann::json::array({ "org.musikcube.test.index-gate" })
                : nlohmann::json::array() },
        };
        return libraries.Configure({ key, "Catalog", backend::SqliteFactoryId, options.dump() }) == MC_OK;
    };
    library::Library::Shared home, studio, another;
    const auto blocked = root / "occupied";
    std::ofstream(blocked).put('X');
    if (!TEST_CHECK(configure("broken", "occupied", true, true) &&
        libraries.OpenView("broken", another) == MC_ERROR_IO))
    {
        return 1;
    }
    if (!TEST_CHECK(libraries.OpenView("local", another) == MC_OK && another) ||
        !TEST_CHECK(libraries.Configure({ "alias", "Alias", backend::SqliteFactoryId,
            nlohmann::json { { "directory", another->Locator() + "." } }.dump() }) == MC_OK &&
            libraries.OpenView("alias", another) == MC_ERROR_BUSY))
    {
        return 1;
    }
    if (!TEST_CHECK(configure("home", "north", true, true) && configure("studio", "south", true, true) &&
        configure("saved", "north", false, false) && configure("filtered", "west", true, false)) ||
        !TEST_CHECK(libraries.OpenView("home", home) == MC_OK && libraries.OpenView("studio", studio) == MC_OK) ||
        !TEST_CHECK(libraries.OpenView("saved", another) == MC_ERROR_BUSY) ||
        !TEST_CHECK(libraries.OpenView("filtered", another) == MC_OK && another->Service()->Sources().empty()))
    {
        return 1;
    }
    auto* northIndexer = home->Service()->Indexer();
    auto* southIndexer = studio->Service()->Indexer();
    if (!TEST_CHECK(northIndexer && southIndexer && home->Service()->Sources().size() == 1 &&
        home->Service()->Sources() == studio->Service()->Sources()))
    {
        return 1;
    }
    const mc_string_view extra { "fixture://extra", 15 };
    const auto paths = [](void* data, const mc_string_view* values, size_t count) {
        auto& paths = *static_cast<std::vector<std::string>*>(data);
        for (size_t i = 0; i < count; ++i) {
            paths.emplace_back(values[i].data, values[i].length);
        }
    };
    std::vector<std::string> homePaths, studioPaths;
    if (!TEST_CHECK(libraries.Select("home", context) == MC_OK && mc_indexer_add_path(context, extra) == MC_OK &&
        mc_indexer_read_paths(context, paths, &homePaths) == MC_OK && homePaths.size() == 2 &&
        mc_indexer_remove_path(context, extra) == MC_OK) ||
        !TEST_CHECK(libraries.Select("studio", context) == MC_OK &&
        mc_indexer_read_paths(context, paths, &studioPaths) == MC_OK &&
        studioPaths == std::vector<std::string> { "fixture://south" }))
    {
        return 1;
    }
    std::promise<void> northDone, southDone, southStarted, releaseSouth;
    auto holdSouth = releaseSouth.get_future();
    auto finishNorth = northIndexer->Finished.Subscribe([&](int) { northDone.set_value(); });
    auto startSouth = southIndexer->Started.Subscribe([&] { southStarted.set_value(); holdSouth.wait(); });
    auto finishSouth = southIndexer->Finished.Subscribe([&](int) { southDone.set_value(); });
    unsigned indexEvents = 0;
    if (mc_indexer_set_callback(context, [](void* data, mc_indexer_event, int) {
        ++*static_cast<unsigned*>(data);
    }, &indexEvents) != MC_OK) {
        return 1;
    }
    northIndexer->Schedule(Indexer::SyncType::Sources);
    if (mc_indexer_schedule(context, MC_INDEXER_SCAN_ALL) != MC_OK) {
        return 1;
    }
    northDone.get_future().wait();
    southStarted.get_future().wait();
    int64_t northId = 0, southId = 0;
    int valid = TEST_CHECK(hasTrack(home, "north", northId));
    valid &= TEST_CHECK(libraries.Select("home", context) == MC_OK && mc_context_dispatch(context) == MC_OK &&
        indexEvents == 0);
    for (const auto& item : { std::pair { home, 'A' }, std::pair { studio, 'B' } }) {
        const auto thumbs = sdk::fs::pathFromUtf8(item.first->Locator()) / "thumbs";
        std::filesystem::create_directories(thumbs);
        std::ofstream(thumbs / "1.jpg", std::ios::binary).put(item.second);
        valid &= TEST_CHECK(hasArtwork(item.first, item.second));
    }
    /* the context worker runs these reads in order. the marker proves both
    results are ready while the dispatcher still has their callbacks. */
    struct Deliveries {
        unsigned search = 0;
        unsigned artwork = 0;
    } deliveries;
    const mc_library northHandle { home };
    const mc_track_search options = MC_TRACK_SEARCH_DEFAULT;
    mc_request_id request = 0;
    valid &= TEST_CHECK(mc_library_open_track_search_async(context, &northHandle, &options,
        [](mc_result status, mc_track_list* tracks, const mc_error*, void* data) {
            if (status == MC_ERROR_STALE_SNAPSHOT && !tracks) {
                ++static_cast<Deliveries*>(data)->search;
            }
            mc_track_list_destroy(&tracks);
        }, &deliveries, &request) == MC_OK);
    valid &= TEST_CHECK(mc_library_read_thumbnail_async(context, &northHandle, 1,
        [](mc_result status, mc_byte_view image, const mc_error*, void* data) {
            if (status == MC_ERROR_STALE_SNAPSHOT && !image.length) {
                ++static_cast<Deliveries*>(data)->artwork;
            }
        }, &deliveries, &request) == MC_OK);
    std::promise<void> workerFinished;
    const auto marker = ffi::submit_request(context, [&] {
        workerFinished.set_value();
        return MC_OK;
    }, [](mc_result, void*) {}, nullptr, &request);
    valid &= TEST_CHECK(marker == MC_OK);
    if (marker == MC_OK) {
        workerFinished.get_future().wait();
    }
    finishNorth.Reset();
    valid &= TEST_CHECK(libraries.Close("home") == MC_OK);
    valid &= TEST_CHECK(mc_context_dispatch(context) == MC_OK && deliveries.search == 1 && deliveries.artwork == 1);
    valid &= TEST_CHECK(!hasArtwork(home, 'A') && !hasTrack(home, "north", northId));
    releaseSouth.set_value();
    southDone.get_future().wait();
    valid &= TEST_CHECK(hasTrack(studio, "south", southId) && southId == northId);
    for (const auto* name : { "north", "south" }) {
        std::ifstream file(root / name / "source_org.musikcube.test.index-gate.json");
        const auto settings = nlohmann::json::parse(file, nullptr, false);
        valid &= TEST_CHECK(settings.is_object() && settings.value("last_uri", "") == std::string("fixture://") + name);
    }
    valid &= TEST_CHECK(libraries.OpenView("saved", another) == MC_OK && !another->Service()->Indexer() &&
        hasTrack(another, "north", northId) && hasArtwork(another, 'A'));
    valid &= TEST_CHECK(libraries.Select("saved", context) == MC_OK &&
        mc_indexer_add_path(context, extra) == MC_ERROR_UNSUPPORTED && mc_indexer_cancel(context) == MC_ERROR_UNSUPPORTED);
    valid &= TEST_CHECK(mc_context_dispatch(context) == MC_OK && indexEvents == 0 &&
        mc_indexer_set_callback(context, nullptr, nullptr) == MC_OK);
    return valid ? 0 : 1;
}
