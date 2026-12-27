#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/support/Settings.h>
#include <musikcore/common/ServerSettings.h>
#include <musikcore/support/Common.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cstdio>
#include <cstdlib>

static void require(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "plugin settings: %s\n", message);
        std::abort();
    }
}

static void checkUpgrade(std::string_view scenario) {
    using namespace musik::core;
    const auto directory = std::filesystem::u8path(GetDataDirectory());
    if (scenario == "devices") {
        std::ofstream(directory / "plugin_coreaudioioutput.json") << R"({"device_id":"speakers"})";
        std::ofstream(directory / "plugin_wasapiioutput.json") << R"({"device_id":"old"})";
        constexpr auto wasapi = "output_device_871cb3c2-0002-49cd-9410-5207cb3cfd4a";
        std::ofstream(directory / "playback.json") << nlohmann::json { { wasapi, "" } };
        const auto playback = Settings::ForComponent("playback");
        require(playback->GetString("output_device_7277a19f-a5f7-4123-ac2d-c36273097b72") == "speakers",
            "preserve output device");
        require(playback->GetString(wasapi).empty(), "respect an explicit switch to the system default");
        return;
    }
    const auto server = directory / "plugin_musikcubeserver(wss,http).json";
    const auto current = directory / "plugin_remoteserver.json";
    std::ofstream(server) << R"({
        "websocket_server_enabled": false, "http_server_enabled": false,
        "websocket_server_port": 27905, "http_server_port": 27906, "password": "old:secret"
    })";
    if (scenario == "current") {
        std::ofstream(current) << R"({"password": "new"})";
    }
    if (scenario == "broken") {
        std::ofstream(server) << "{";
    }
    if (scenario == "invalid") {
        std::ofstream(current) << R"({"http_server_enabled":true,"password":false})";
    }

    const auto store = Settings::ForPlugin(serverprefs::PluginName);
    if (scenario == "current") {
        require(store->GetString("password") == "new", "keep existing 4.0 settings");
        return;
    }
    require(!store->GetBool("http_server_enabled", true), "keep the audio server disabled");
    require(!store->GetBool("websocket_server_enabled", true), "keep the metadata server disabled");
    if (scenario == "broken" || scenario == "invalid") {
        Settings::SavePluginSettings();
        if (scenario == "broken") {
            require(!std::filesystem::exists(current), "do not publish failed migration");
        }
        else {
            const auto saved = nlohmann::json::parse(std::ifstream(current));
            require(saved.at("password") == false, "do not overwrite a damaged profile");
        }
        return;
    }
    require(store->GetString("password") == "old:secret", "preserve the server password");
    require(store->GetInt("http_server_port", 0) == 27906 && store->GetInt("websocket_server_port", 0) == 27905,
        "preserve custom server ports");
    std::ofstream(directory / "plugin_supereqidsp.json") << R"({"enabled":true, "65":4.5})";
    const auto eq = Settings::ForPlugin("SuperEq");
    require(eq->GetBool("enabled", false) && eq->GetDouble("65", 0) == 4.5, "preserve equalizer settings");
    Settings::SavePluginSettings();
    require(std::filesystem::exists(current), "persist upgraded settings");
}

int main(int argc, char** argv) {
    if (argc == 2) {
        checkUpgrade(argv[1]);
        return 0;
    }

    auto settings = musik::core::plugin::SettingsService("settings writer test");
    auto other = musik::core::plugin::SettingsService("other settings test");

    /* reads of missing keys store the fallback. reject malformed input before
    it can reach a callback or prevent the next batch from being saved. */
    constexpr auto invalidKey = "key\xff";
    const mc_integer_setting integer {
        .key = invalidKey,
        .default_value = 1,
        .minimum = 0,
        .maximum = 2,
    };
    int32_t count = 0;
    bool enabled = false;
    double number = 0;
    bool called = false;
    const auto read = [](void* data, mc_string_view) {
        *static_cast<bool*>(data) = true;
    };
    require(
        settings.read_text(settings.context, "missing", "\xff", read, &called) == MC_ERROR_INVALID_ARGUMENT && !called,
        "reject malformed text fallback before delivery");
    require(
        settings.read_text(settings.context, invalidKey, "ok", read, &called) == MC_ERROR_INVALID_ARGUMENT && !called,
        "reject malformed text key before delivery");
    require(settings.read_integer(settings.context, &integer, &count) == MC_ERROR_INVALID_ARGUMENT && count == 0,
        "reject malformed integer key");
    require(
        settings.read_boolean(settings.context, invalidKey, true, &enabled) == MC_ERROR_INVALID_ARGUMENT && !enabled,
        "reject malformed boolean key");
    require(settings.read_number(settings.context, invalidKey, 1, &number) == MC_ERROR_INVALID_ARGUMENT && number == 0,
        "reject malformed number key");
    require(settings.read_text(settings.context, "empty", nullptr, read, &called) == MC_OK && called,
        "accept an omitted text fallback");

    const mc_setting_entry entries[] {
        { .key = "locked", .value = { .type = MC_SETTING_BOOLEAN, .data = { .boolean = true, }, }, },
        { .key = "duration", .value = { .type = MC_SETTING_NUMBER, .data = { .number = 73.5, }, }, },
        { .key = "preset", .value = { .type = MC_SETTING_TEXT, .data = { .text = { "folder/last.milk", 16 }, }, }, },
    };
    require(settings.write_values(settings.context, entries, std::size(entries)) == MC_OK, "save batch");
    const mc_integer_setting wholeSeconds {
        .key = "duration",
        .default_value = 30,
        .minimum = 0,
        .maximum = 120,
    };
    require(settings.read_integer(settings.context, &wholeSeconds, &count) == MC_OK && count == 30,
        "fractional seconds must not be truncated to an integer");
    require(settings.read_number(settings.context, "locked", 42, &number) == MC_OK && number == 42,
        "a boolean is not a number");
    bool locked = false;
    require(settings.read_boolean(settings.context, "locked", false, &locked) == MC_OK && locked,
        "read saved value");
    require(other.read_boolean(other.context, "locked", false, &locked) == MC_OK && !locked,
        "writes stay scoped to their own plugin");
    const auto file = std::filesystem::path(musik::core::GetDataDirectory()) / "plugin_settingswritertest.json";
    {
        std::ifstream input(file);
        nlohmann::json saved;
        input >> saved;
        require(!saved.contains("missing") && saved.at("empty") == "", "only valid defaults were persisted");
        require(saved["locked"] == true && saved["duration"] == 73.5 && saved["preset"] == "folder/last.milk",
            "batch persisted through real store");
    }
    auto invalid = entries[1];
    invalid.value.data.number = std::numeric_limits<double>::quiet_NaN();
    auto changed = entries[0];
    changed.value.data.boolean = false;
    const mc_setting_entry batch[] { changed, invalid };
    require(settings.write_values(settings.context, batch, 2) == MC_ERROR_INVALID_ARGUMENT,
        "reject entire invalid batch before mutation");
    require(settings.read_boolean(settings.context, "locked", false, &locked) == MC_OK && locked,
        "valid prefix of rejected batch did not apply");
    require(settings.write_values(settings.context, nullptr, 1) == MC_ERROR_INVALID_ARGUMENT, "reject missing entries");
    require(settings.write_values(settings.context, nullptr, 0) == MC_OK, "empty update succeeds");
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);
    require(settings.write_values(settings.context, &changed, 1) == MC_ERROR_IO, "report persistence failure");
    require(settings.read_boolean(settings.context, "locked", false, &locked) == MC_OK && locked,
        "failed persistence did not mutate memory");
    std::filesystem::remove(file);
}
