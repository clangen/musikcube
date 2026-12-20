#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/support/Settings.h>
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

int main() {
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
