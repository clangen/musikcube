#include "../../support/PluginTestDispatcher.h"
#include <musikcore/common/Filesystem.h>
#include <musikcore/api-impl/plugin/PluginRegistry.h>
#include "../../support/plugins/PluginCandidates.h"

#include <cstdio>
#include <cstdlib>
#include <thread>

using musik::core::ffi::PluginRegistry;

/* assertions remain active in Release; CTest bounds fixture work. */
static void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "plugin discovery: %s\n", message);
        std::abort();
    }
}

/* a disabled file stays listable by filename even if the native loader could never open it. */
static void checkDisabled(const std::string& valid) {
    PluginCandidates candidates(musik::core::sdk::fs::pathFromUtf8(valid).parent_path() / "discovery-runs");
    const auto path = candidates.Add(musik::core::sdk::fs::pathFromUtf8(valid), "valid-\xe9\x9f\xb3\xe6\xa5\xbd");
    fs::resize_file(musik::core::sdk::fs::pathFromUtf8(path), 0);
    unsigned initialized = 0;
    unsigned shutdown = 0;
    PluginRegistry registry(pluginTestDispatcher(), [&](mc_log_level, mc_string_view, mc_string_view text) {
        const std::string message(text.data, text.length);
        initialized += message == "initialize";
        shutdown += message == "shutdown";
    });
    require(registry.Initialize(candidates.Directory(),
                [&](const std::string& filename) {
                    require(filename == musik::core::sdk::fs::pathToUtf8(musik::core::sdk::fs::pathFromUtf8(path).filename()),
                        "selection receives the UTF-8 basename");
                    require(registry.ListPlugins().empty(), "candidate is unpublished during selection");
                    return false;
                }) == MC_OK,
        "disabled candidate is cataloged");
    const auto catalog = registry.ListPlugins();
    require(catalog.size() == 1 && !catalog.front().enabled && catalog.front().id.empty() && catalog.front().name.empty() &&
            musik::core::sdk::fs::pathFromUtf8(catalog.front().filename) ==
                musik::core::sdk::fs::pathFromUtf8(path),
        "disabled candidate is listed without descriptor metadata");
    require(initialized == 0 && shutdown == 0, "disabled candidate never enters lifecycle hooks");
    require(!registry.Find<mc_output_factory>(catalog.front().id), "disabled plugin cannot supply an output");
    require(registry.Initialize(candidates.Directory()) == MC_ERROR_IN_FLIGHT, "session initializes only once");
}

/* rejection diagnostics identify failures without hiding later valid candidates.
fatal lifecycle reentry has separate subprocess coverage. */
static void checkDiscovery(const std::string& valid, const std::string& failed, const std::string& noEntry) {
    PluginCandidates candidates(musik::core::sdk::fs::pathFromUtf8(valid).parent_path() / "discovery-runs");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(failed), "01-failed");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(valid), "02-valid");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(noEntry), "03-not-a-plugin");
#ifndef _WIN32
    candidates.AddBrokenLink(musik::core::sdk::fs::pathFromUtf8(valid));
#endif
    std::vector<std::string> failures;
    PluginRegistry registry(pluginTestDispatcher(), [&](mc_log_level, mc_string_view tag, mc_string_view text) {
        if (std::string(tag.data, tag.length) == "PluginRegistry") {
            failures.emplace_back(text.data, text.length);
        }
    });
    require(registry.Initialize(candidates.Directory()) == MC_OK, "optional failures leave session usable");
    require(registry.ListPlugins().size() == 1 && registry.ListPlugins().front().id == "org.musikcube.fixture",
        "only valid candidates are published");
#ifndef _WIN32
    require(failures.size() == 2 && failures.front().find("00-broken") != std::string::npos,
        "broken links are diagnosed without stopping discovery");
#else
    require(failures.size() == 1, "failed candidate is diagnosed");
#endif
    require(failures.back().find("01-failed") != std::string::npos &&
            failures.back().find("provider detail") != std::string::npos,
        "copied failure identifies the plugin and its diagnostic");
}

/* initialization validates thread and session state before doing I/O. missing
folders are empty sessions; actual directory failures close the failed session. */
static void checkInitialization(const std::string& valid) {
    PluginCandidates candidates(musik::core::sdk::fs::pathFromUtf8(valid).parent_path() / "discovery-runs");
    PluginRegistry registry(pluginTestDispatcher());
    std::thread worker([&] {
        require(registry.Initialize(candidates.Directory()) == MC_ERROR_WRONG_THREAD, "worker initialization rejected");
    });
    worker.join();
    require(registry.Initialize("") == MC_ERROR_INVALID_ARGUMENT, "empty path rejected");
    require(registry.Initialize(std::string("bad\0path", 8)) == MC_ERROR_INVALID_ARGUMENT, "embedded NUL rejected");
    require(registry.Initialize(candidates.Directory("absent")) == MC_OK, "missing directory is a valid empty session");
    require(registry.ListPlugins().empty() && !registry.Find<mc_output_factory>("absent"),
        "empty session has no plugins or output");
    require(registry.Initialize(candidates.Directory()) == MC_ERROR_IN_FLIGHT, "running session cannot rescan");
    require(registry.Shutdown() == MC_OK, "empty session shuts down");
    require(registry.Initialize(candidates.Directory()) == MC_ERROR_CANCELLED, "closed session cannot restart");

    PluginRegistry failed(pluginTestDispatcher());
    const auto file = candidates.Add(musik::core::sdk::fs::pathFromUtf8(valid), "not-a-directory");
    require(failed.Initialize(file) == MC_ERROR_IO, "file cannot be scanned as a directory");
    require(failed.ListPlugins().empty(), "directory failure publishes no partial catalog");
    require(failed.Initialize(candidates.Directory()) == MC_ERROR_CANCELLED, "failed session requires a new registry");
}

/* throwing selection and logging callbacks cannot escape the registry. bad
selection skips that candidate while another candidate can still initialize. */
static void checkCallbackFailures(const std::string& valid, const std::string& failed) {
    PluginCandidates candidates(musik::core::sdk::fs::pathFromUtf8(valid).parent_path() / "discovery-runs");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(failed), "01-failed");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(valid), "02-valid");
    PluginRegistry registry(pluginTestDispatcher(), [](mc_log_level, mc_string_view, mc_string_view) {
        throw std::runtime_error("log sink failed");
    });
    require(registry.Initialize(candidates.Directory(),
                [](const std::string& filename) {
                    if (filename.starts_with("01-failed")) {
                        throw std::runtime_error("selection failed");
                    }
                    return true;
                }) == MC_OK &&
            registry.ListPlugins().size() == 1,
        "callback failures stay local to a candidate");
}

/* fixtures compile as C and are copied into isolated per-scenario directories. */
int main(int argc, char** argv) {
    require(argc == 4, "expected valid, failed, and missing-entry fixture paths");
    checkDisabled(argv[1]);
    checkDiscovery(argv[1], argv[2], argv[3]);
    checkInitialization(argv[1]);
    checkCallbackFailures(argv[1], argv[2]);
}
