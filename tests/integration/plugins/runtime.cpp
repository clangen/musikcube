#include <musikcore/common/Filesystem.h>
#include <musikcore/context.h>
#include <musikcore/plugins.h>
#include "../../support/host-wakeup.h"
#include <chrono>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

/* public-C-API consumer: provider negotiation must work through the actual
shared runtime as well as the private host's focused concurrency tests. */
static void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "provider runtime: %s\n", message);
        std::abort();
    }
}

/* all counters are touched only by the owner-thread log callback. */
struct Observations {
    unsigned initialized = 0;
    unsigned failedInitialize = 0;
    unsigned failedShutdown = 0;
    unsigned rejected = 0;
};

/* copy callback-scoped values so the test can check them after reading. */
struct Settings {
    bool enabled = false;
    double seconds = 0;
    std::string label;
    unsigned count = 0;
};

static void MC_CALL recordSetting(void* data, const mc_plugin_setting* setting) {
    auto& settings = *static_cast<Settings*>(data);
    const std::string key(setting->key);
    if (key == "enabled" && setting->value.type == MC_SETTING_BOOLEAN) {
        settings.enabled = setting->value.data.boolean;
        ++settings.count;
    }
    else if (key == "seconds" && setting->value.type == MC_SETTING_NUMBER) {
        settings.seconds = setting->value.data.number;
        ++settings.count;
    }
    else if (key == "label \xe2\x99\xab" && setting->value.type == MC_SETTING_TEXT) {
        require(!setting->allow_empty, "a nonempty default requires a nonempty label");
        settings.label.assign(setting->value.data.text.data, setting->value.data.text.length);
        ++settings.count;
    }
}

/* settings are read and written through the same public API as the app UI. */
static void checkSettings(mc_context* context) {
    const char* plugin = "org.musikcube.fixture";
    Settings defaults;
    const char* missing = "missing";
    require(mc_plugin_read_settings(context, missing, recordSetting, &defaults) == MC_ERROR_NOT_FOUND &&
        mc_plugin_write_settings(context, missing, nullptr, 0) == MC_ERROR_NOT_FOUND && !defaults.count,
        "unknown plugin settings report not found");
    require(mc_plugin_read_settings(context, plugin, recordSetting, &defaults) == MC_OK && defaults.count == 3 &&
        defaults.enabled && defaults.seconds == 2.5 && defaults.label == "default", "read mixed defaults");

    mc_setting_entry entry {};
    entry.key = "seconds";
    entry.value.type = MC_SETTING_NUMBER;
    entry.value.data.number = 11.0;
    require(mc_plugin_write_setting(context, plugin, &entry) == MC_ERROR_INVALID_ARGUMENT, "reject out-of-range setting");
    entry.value.type = MC_SETTING_BOOLEAN;
    entry.value.data.boolean = true;
    require(mc_plugin_write_setting(context, plugin, &entry) == MC_ERROR_INVALID_ARGUMENT, "reject wrong setting type");
    entry.value.type = MC_SETTING_NUMBER;
    entry.value.data.number = 3.5;
    require(mc_plugin_write_setting(context, plugin, &entry) == MC_OK, "save number");
    entry.key = "enabled";
    entry.value.type = MC_SETTING_BOOLEAN;
    entry.value.data.boolean = false;
    require(mc_plugin_write_setting(context, plugin, &entry) == MC_OK, "save boolean");
    entry.key = "label \xe2\x99\xab";
    entry.value.type = MC_SETTING_TEXT;
    entry.value.data.text = { "saved", 5 };
    require(mc_plugin_write_setting(context, plugin, &entry) == MC_OK, "save text");
    entry.value.data.text = {};
    require(mc_plugin_write_setting(context, plugin, &entry) == MC_ERROR_INVALID_ARGUMENT,
        "reject clearing a label with a nonempty default");
    Settings saved;
    require(mc_plugin_read_settings(context, plugin, recordSetting, &saved) == MC_OK && saved.count == 3 &&
        !saved.enabled && saved.seconds == 3.5 && saved.label == "saved", "read saved mixed settings");
}

/* observe accepted and rejected providers through normal runtime diagnostics;
failed initialization must roll back without preventing a usable context. */
static void MC_CALL logged(void* state, mc_log_level, mc_string_view tag, mc_string_view text) {
    auto& seen = *static_cast<Observations*>(state);
    const std::string component(tag.data ? tag.data : "", tag.length);
    const std::string message(text.data ? text.data : "", text.length);
    if (component == "fixture" && message == "initialize") {
        ++seen.initialized;
    }
    else if (component == "failed-fixture" && message == "initialize") {
        ++seen.failedInitialize;
    }
    else if (component == "failed-fixture" && message == "shutdown") {
        ++seen.failedShutdown;
    }
    else if (component == "PluginRegistry") {
        ++seen.rejected;
    }
}

/* repeated contexts exercise session restart without retaining the C module's
host table or callbacks from the preceding context. no library/audio is needed. */
int main(int argc, char** argv) {
    require(argc == 1, "no ambient runtime configuration arguments");

    /* keep the selected directory distinct from the executable default. a
    restart that silently switches directories must fail to find the fixture. */
    const auto runtime = musik::core::sdk::fs::pathFromUtf8(argv[0]).parent_path();
    const auto selected = runtime / "selected-plugins";
    std::filesystem::rename(runtime / "plugins", selected);
    std::filesystem::create_directory(runtime / "plugins");
    const auto utf8 = selected.u8string();
    const std::string plugins(utf8.begin(), utf8.end());
    std::string fixtureFilename;
    for (unsigned run = 0; run < 5; ++run) {
        mc_context* context = nullptr;
        mc_error* error = nullptr;
        Observations seen;
        auto* event = test_host_event_create();
        require(event != nullptr, "host wakeup event created");
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        options.flags = MC_CONTEXT_ENABLE_LOGGING;

        /* omitted directory on restart must reuse the process's selected
        directory, just as explicitly selecting it again does. */
        if (run != 1) {
            options.plugin_directory = plugins.c_str();
        }

        options.wakeup = test_host_event_signal;
        options.wakeup_user_data = event;
        options.log = logged;
        options.log_user_data = &seen;
        const auto status = mc_context_create(&options, &context, &error);
        if (status != MC_OK) {
            const auto text = mc_error_get_message(error);
            std::fprintf(stderr, "create: %d %.*s\n", status, static_cast<int>(text.length), text.data ? text.data : "");
        }
        require(status == MC_OK, "plugins-only context starts with C provider");
        mc_error_destroy(&error);
        if (run == 3) {
            const char* plugin = "org.musikcube.fixture";
            Settings rows;
            require(mc_plugin_read_settings(context, plugin, recordSetting, &rows) == MC_ERROR_NOT_FOUND &&
                mc_plugin_write_settings(context, plugin, nullptr, 0) == MC_ERROR_NOT_FOUND && !rows.count,
                "an unopened plugin has no known ID");
            std::string skipped;
            require(mc_plugins_list(context, [](void* data, const mc_plugin_info* row) {
                if (!*row->id && !*row->name && !*row->version && !row->enabled) {
                    static_cast<std::string*>(data)->assign(row->filename);
                }
            }, &skipped) == MC_OK && skipped == fixtureFilename, "skipped candidate retains its filename");
            require(mc_plugin_set_enabled(context, skipped.c_str(), true) == MC_OK,
                "re-enable skipped candidate by filename");
            require(mc_context_destroy(&context) == MC_OK, "destroy disabled session");
            test_host_event_destroy(event);
            continue;
        }
        /* logging is asynchronous: one dispatch may precede the log worker.
        wait on the normal runtime wakeup instead of assuming inline delivery. */
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (seen.initialized != 1 || seen.rejected != 2 || seen.failedInitialize != 1 || seen.failedShutdown != 1) {
            require(mc_context_dispatch(context) == MC_OK, "startup log dispatch");
            if (seen.initialized != 1 || seen.rejected != 2 || seen.failedInitialize != 1 || seen.failedShutdown != 1) {
                require(std::chrono::steady_clock::now() < deadline && test_host_event_wait(event),
                    "selected directory fixture initializes after restart before deadline");
            }
        }
        require(seen.initialized == 1 && seen.rejected == 2, "optional provider failures leave the valid session usable");
        require(seen.failedInitialize == 1 && seen.failedShutdown == 1, "partial provider state rolled back exactly once");
        if (run == 0) {
            checkSettings(context);
        }
        if (run == 4) {
            Settings restored;
            require(mc_plugin_read_settings(context, "org.musikcube.fixture", recordSetting, &restored) == MC_OK &&
                restored.count == 3 && restored.label == "saved",
                "the UTF-8 plugin name must retain saved settings after restart");
        }
        if (run == 2) {
            require(mc_plugins_list(context, [](void* data, const mc_plugin_info* row) {
                if (std::string_view(row->id) == "org.musikcube.fixture") {
                    static_cast<std::string*>(data)->assign(row->filename);
                }
            }, &fixtureFilename) == MC_OK && !fixtureFilename.empty(), "locate fixture for next session");
            require(mc_plugin_set_enabled(context, fixtureFilename.c_str(), false) == MC_OK,
                "disable fixture for next session");
            Settings current;
            require(mc_plugin_read_settings(context, "org.musikcube.fixture", recordSetting, &current) == MC_OK &&
                current.count == 3, "pending disable preserves live configuration");
        }
        require(mc_context_destroy(&context) == MC_OK && !context, "context shuts down provider session cleanly");
        test_host_event_destroy(event);
    }
}
