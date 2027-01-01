#include <musikcore/paths.hpp>
#include <musikcore/settings.h>
#include <musikcube/shared/LibrarySettings.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    namespace fs = std::filesystem;
    using musik::cube::LibrarySettings;

    void require(bool passed, const char* detail) {
        if (!passed) {
            throw std::runtime_error(detail);
        }
    }

    void checkSettings() {
        const auto root = musik::core::api::ReadPath(MC_PATH_DATA);
        require(!root.empty(), "missing test data directory");
        const fs::path dataDirectory { std::u8string(root.begin(), root.end()) };
        const auto file = dataDirectory / "libraries.json";
        uint64_t revision = 0;
        const auto read = [](void* data, const mc_library_settings* settings) {
            *static_cast<uint64_t*>(data) = settings->revision;
        };
        require(mc_library_settings_read(read, &revision) == MC_OK, "initial read failed");
        const auto initial = LibrarySettings::Read();
        require(initial.order == std::vector<int32_t> { MC_DEFAULT_LOCAL_LIBRARY_ID } &&
                initial.selected == MC_DEFAULT_LOCAL_LIBRARY_ID && !fs::exists(file),
            "missing file did not yield just the default local tab");

        require(initial.defaultLocal.scan_on_startup && initial.defaultLocal.remove_missing_files,
            "default library did not enable both scan options");
        std::ofstream(file) << R"({"servers":[],"tabs":[0],"selected":0,"default_local":{"scan_on_startup":1}})";
        require(mc_library_settings_read(read, &revision) == MC_ERROR_INVALID_ARGUMENT,
            "non-boolean scan preference accepted");
        fs::remove(file);

        const auto utf8 = [](const fs::path& path) {
            const auto bytes = path.u8string();
            return std::string(bytes.begin(), bytes.end());
        };
        const auto live = utf8(dataDirectory / "live");
        const auto archive = utf8(dataDirectory / "archive");
        mc_saved_local_library locals[] {
            {
                .id = 1,
                .name = "Live",
                .directory = live.c_str(),
                .options = {
                    .scan_on_startup = true,
                    .remove_missing_files = false,
                },
            },
            {
                .id = 2,
                .name = "Archive",
                .directory = archive.c_str(),
                .options = MC_LOCAL_LIBRARY_OPTIONS_DEFAULT,
            },
        };
        mc_remote_session_options options = MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        options.host = "home.local";
        options.password = "test password";
        const mc_saved_remote_library server {
            .id = 3,
            .name = "Home",
            .options = &options,
        };
        int32_t tabs[] { server.id, locals[0].id };
        mc_library_settings settings {
            .servers = &server,
            .server_count = 1,
            .locals = locals,
            .local_count = 2,
            .tabs = tabs,
            .tab_count = 2,
            .selected = locals[0].id,
            .revision = revision,
            .default_local = {
                .scan_on_startup = false,
                .remove_missing_files = true,
            },
        };

        /* only mutate the hidden entry so a bad tab cannot mask an invalid library. */
        const auto rejected = [&] {
            return mc_library_settings_save(&settings) == MC_ERROR_INVALID_ARGUMENT && settings.revision == revision;
        };
        const auto hidden = locals[1];
        locals[1].id = MC_DEFAULT_LOCAL_LIBRARY_ID;
        require(rejected(), "accepted a replacement default library");
        locals[1].id = server.id;
        require(rejected(), "accepted a shared local and remote ID");
        locals[1].id = hidden.id;
        locals[1].name = "HOME";
        require(rejected(), "accepted a duplicate library name");
        locals[1].name = hidden.name;
        locals[1].directory = "relative";
        require(rejected(), "accepted a relative library directory");
        const auto malformed = archive + "\xff";
        locals[1].directory = malformed.c_str();
        require(rejected(), "accepted a malformed UTF-8 directory");
        const auto alias = utf8(dataDirectory / "live" / ".");
        locals[1].directory = alias.c_str();
        require(rejected(), "accepted a duplicate library directory");
        const auto defaultDirectory = utf8(dataDirectory / "1");
        locals[1].directory = defaultDirectory.c_str();
        require(rejected(), "accepted a duplicate default directory");
        locals[1].directory = hidden.directory;

        settings.local_count = SIZE_MAX;
        require(rejected(), "accepted an overflowing library count");
        settings.local_count = 2;
        settings.locals = nullptr;
        require(rejected(), "accepted a missing local array");
        settings.locals = locals;
        tabs[0] = tabs[1];
        require(rejected(), "accepted a duplicate tab");
        tabs[0] = 4;
        require(rejected(), "accepted an unknown tab");
        tabs[0] = server.id;
        settings.selected = locals[1].id;
        require(rejected() && !fs::exists(file), "invalid settings reached disk");

        require(!fs::exists(dataDirectory / "settings.json"), "rejected edit wrote application preferences");
        settings.selected = locals[0].id;
        options.struct_size = offsetof(mc_remote_session_options, http_tls_allow_untrusted_certificate) - 1;
        require(rejected(), "accepted a truncated required field");
        ++options.struct_size;
        options.max_pending_queries = 1;
        require(mc_library_settings_save(&settings) == MC_OK, "rejected the required remote options prefix");
        options.struct_size = offsetof(mc_remote_session_options, max_pending_queries) + sizeof(options.max_pending_queries) - 1;
        require(mc_library_settings_save(&settings) == MC_OK, "read a partial remote option");
        ++options.struct_size;
        require(mc_library_settings_save(&settings) == MC_ERROR_INVALID_ARGUMENT, "ignored a complete queue limit");
        options.max_pending_queries = 0;
        options.struct_size = sizeof(options);
        require(mc_library_settings_save(&settings) == MC_OK && settings.revision != revision && fs::exists(file) &&
                !fs::exists(dataDirectory / "live"),
            "saving tabs failed or created a library");
        auto saved = LibrarySettings::Read();
        const std::vector<int32_t> order { server.id, locals[0].id };
        require(saved.order == order && saved.selected == locals[0].id && saved.locals.size() == 2 &&
                saved.locals[1].directory == archive && saved.remotes.size() == 1,
            "mixed tabs or hidden entry lost");

        auto other = saved;
        const auto daemonId = saved.NextId();
        auto& daemon = saved.remotes.emplace_back();
        daemon.id = daemonId;
        daemon.connectLocal = true;
        saved.locals[0].name = "Concerts";
        require(saved.Save() == MC_OK, "renaming a local library failed");
        const auto stale = settings.revision;
        require(mc_library_settings_save(&settings) == MC_ERROR_STALE_SNAPSHOT && settings.revision == stale,
            "stale edit accepted or revision changed");
        require(other.Select(server.id) == MC_ERROR_STALE_SNAPSHOT && other.selected == locals[0].id,
            "stale edit changed the selection");
        auto updated = LibrarySettings::Read();
        require(updated.order == order && updated.selected == locals[0].id && updated.locals.size() == 2 &&
                updated.locals[0].name == "Concerts" && updated.locals[0].directory == live &&
                updated.remotes.size() == 2 && updated.remotes[0].password == options.password,
            "local edit lost library settings");

        require(!updated.defaultLocal.scan_on_startup && updated.defaultLocal.remove_missing_files &&
                updated.locals[0].options.scan_on_startup && !updated.locals[0].options.remove_missing_files &&
                updated.locals[1].options.scan_on_startup && updated.locals[1].options.remove_missing_files,
            "rename or visibility changed the scan preferences");

        /* forgetting a library removes its entry without touching its database. */
        const auto directory = dataDirectory / "archive";
        fs::create_directories(directory);
        const auto database = directory / "musik.db";
        std::ofstream(database) << "preserve";
        updated.locals.pop_back();
        require(updated.Save() == MC_OK, "forgetting a library failed");
        const auto remaining = LibrarySettings::Read();
        require(remaining.locals.size() == 1 && remaining.remotes.size() == 2 && remaining.remotes[1].connectLocal &&
                remaining.remotes[1].id == daemonId && remaining.remotes[1].host.empty(),
            "forgetting a library lost hidden server settings");
        std::string contents;
        std::ifstream(database) >> contents;
        require(contents == "preserve", "forgetting a library modified its database");
    }
}

int main() {
    try {
        checkSettings();
        return 0;
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
