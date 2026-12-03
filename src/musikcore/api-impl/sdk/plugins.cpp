#include <musikcore/plugins.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include "../common/error.h"
#include "settings-shape.h"
#include <algorithm>

using namespace musik::core;

namespace {
    std::string pluginFilename(const std::string& path) {
        return sdk::fs::pathToUtf8(sdk::fs::pathFromUtf8(path).filename());
    }

    mc_result resolveConfiguration(std::string_view id, ffi::PluginRegistry::Capability<mc_configuration_api>& config,
        std::string& settingsName)
    {
        auto name = plugin::FindPluginName(id);
        if (!name) {
            return MC_ERROR_NOT_FOUND;
        }
        config = plugin::FindConfiguration(id);
        settingsName = std::move(*name);
        return config ? MC_OK : MC_ERROR_UNSUPPORTED;
    }

    mc_string_view pluginView(std::string_view text) {
        return { text.data(), text.size() };
    }

    std::string_view pluginText(mc_string_view text) {
        return std::string_view(text.data ? text.data : "", text.length);
    }
}

mc_result MC_CALL mc_plugins_list(mc_plugin_info_fn read, void* data) {
    if (!read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto thread = plugin::ValidateCallingThread();
    if (thread != MC_OK) {
        return thread;
    }
    return ffi::exception_barrier(nullptr, [&] {
        auto plugins = plugin::ListPlugins();
        const auto prefs = Settings::ForComponent(prefs::components::Plugins);
        for (auto& plugin : plugins) {
            plugin.filename = pluginFilename(plugin.filename);
            plugin.enabled = prefs->GetBool(plugin.filename, true);
        }
        for (const auto& plugin : plugins) {
            const mc_plugin_info row {
                .id = pluginView(plugin.id),
                .name = pluginView(plugin.name),
                .version = pluginView(plugin.version),
                .filename = pluginView(plugin.filename),
                .enabled = plugin.enabled,
            };
            read(data, &row);
        }
        return MC_OK;
    });
}

mc_result MC_CALL mc_plugin_set_enabled(mc_string_view filename, bool enabled) {
    if (!ffi::valid_text(filename, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto thread = plugin::ValidateCallingThread();
    if (thread != MC_OK) {
        return thread;
    }
    return ffi::exception_barrier(nullptr, [&] {
        auto key = pluginText(filename);
        const auto plugins = plugin::ListPlugins();
        if (!std::ranges::any_of(plugins, [key](const auto& plugin) { return pluginFilename(plugin.filename) == key; })) {
            return MC_ERROR_NOT_FOUND;
        }
        auto prefs = Settings::ForComponent(prefs::components::Plugins);
        return prefs->SetValues({ { std::string(key), enabled } }, true) ? MC_OK : MC_ERROR_IO;
    });
}

mc_result MC_CALL mc_plugin_read_settings(mc_string_view id, mc_plugin_setting_fn read, void* data) {
    if (!read || !ffi::valid_text(id, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto thread = plugin::ValidateCallingThread();
    if (thread != MC_OK) {
        return thread;
    }
    return ffi::exception_barrier(nullptr, [&]() -> mc_result {
        ffi::PluginRegistry::Capability<mc_configuration_api> configuration;
        std::string settingsName;
        const auto lookup = resolveConfiguration(pluginText(id), configuration, settingsName);
        if (lookup != MC_OK) {
            return lookup;
        }
        auto settings = plugin::SettingsService(settingsName);
        return configuration.Invoke([&](const mc_configuration_api& schema) -> mc_result {
            for (size_t i = 0; i < schema.integer_count; ++i) {
                const auto& field = schema.integers[i];
                mc_plugin_setting row {};
                row.key = field.key;
                row.minimum = field.minimum;
                row.maximum = field.maximum;
                row.value.type = MC_SETTING_INTEGER;
                const auto status = settings.read_integer(settings.context, &field, &row.value.data.integer);
                if (status != MC_OK) {
                    return status;
                }
                read(data, &row);
            }
            for (size_t i = 0; i < schema.boolean_count; ++i) {
                const auto& field = schema.booleans[i];
                mc_plugin_setting row {};
                row.key = field.key;
                row.value.type = MC_SETTING_BOOLEAN;
                const auto status = settings.read_boolean(
                    settings.context, field.key, field.default_value, &row.value.data.boolean);
                if (status != MC_OK) {
                    return status;
                }
                read(data, &row);
            }
            for (size_t i = 0; i < schema.number_count; ++i) {
                const auto& field = schema.numbers[i];
                mc_plugin_setting row {};
                row.key = field.key;
                row.minimum = field.minimum;
                row.maximum = field.maximum;
                row.precision = field.precision;
                row.value.type = MC_SETTING_NUMBER;
                const auto status = settings.read_number(
                    settings.context, field.key, field.default_value, &row.value.data.number);
                if (status != MC_OK) {
                    return status;
                }
                if (row.value.data.number < field.minimum || row.value.data.number > field.maximum) {
                    row.value.data.number = field.default_value;
                }
                read(data, &row);
            }
            const auto store = Settings::ForPlugin(settingsName);
            for (size_t i = 0; i < schema.text_count; ++i) {
                const auto& field = schema.texts[i];
                const std::string key(field.key.data, field.key.length);
                const std::string fallback(field.default_value.data ? field.default_value.data : "",
                    field.default_value.length);
                const auto value = store->GetString(key, fallback);
                mc_plugin_setting row {};
                row.key = field.key;
                row.value.type = MC_SETTING_TEXT;
                row.value.data.text = { value.data(), value.size() };
                row.allow_empty = !fallback.empty();
                read(data, &row);
            }
            return MC_OK;
        });
    });
}

mc_result MC_CALL mc_plugin_write_settings(mc_string_view id, const mc_setting_entry* entries, size_t count) {
    if (!ffi::valid_text(id, false) || !ffi::valid_setting_entries(entries, count)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto thread = plugin::ValidateCallingThread();
    if (thread != MC_OK) {
        return thread;
    }
    return ffi::exception_barrier(nullptr, [&]() -> mc_result {
        ffi::PluginRegistry::Capability<mc_configuration_api> configuration;
        std::string settingsName;
        const auto lookup = resolveConfiguration(pluginText(id), configuration, settingsName);
        if (lookup != MC_OK) {
            return lookup;
        }
        nlohmann::json updates = nlohmann::json::object();
        const auto valid = configuration.Invoke([&](const mc_configuration_api& schema) -> mc_result {
            for (size_t index = 0; index < count; ++index) {
                const auto& entry = entries[index];
                const auto key = pluginText(entry.key);
                if (updates.contains(std::string(key))) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                const auto find = [&](const auto* fields, size_t count) -> decltype(fields) {
                    for (size_t i = 0; i < count; ++i) {
                        if (pluginText(fields[i].key) == key) {
                            return &fields[i];
                        }
                    }
                    return nullptr;
                };
                const auto& value = entry.value;
                if (const auto* field = find(schema.integers, schema.integer_count)) {
                    if (value.type != MC_SETTING_INTEGER || value.data.integer < field->minimum ||
                        value.data.integer > field->maximum)
                    {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                }
                else if (find(schema.booleans, schema.boolean_count)) {
                    if (value.type != MC_SETTING_BOOLEAN) {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                }
                else if (const auto* field = find(schema.numbers, schema.number_count)) {
                    if (value.type != MC_SETTING_NUMBER || value.data.number < field->minimum ||
                        value.data.number > field->maximum)
                    {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                }
                else if (find(schema.texts, schema.text_count)) {
                    if (value.type != MC_SETTING_TEXT) {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                }
                else {
                    return MC_ERROR_NOT_FOUND;
                }
                updates[std::string(key)] = Settings::EncodeValue(entry.value);
            }
            return MC_OK;
        });
        if (valid != MC_OK) {
            return valid;
        }
        return !count || Settings::ForPlugin(settingsName)->SetValues(updates, true) ? MC_OK : MC_ERROR_IO;
    });
}

mc_result MC_CALL mc_plugin_write_setting(mc_string_view id, const mc_setting_entry* entry) {
    if (!entry) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return mc_plugin_write_settings(id, entry, 1);
}

mc_result MC_CALL mc_plugin_apply_settings(mc_string_view id) {
    if (!ffi::valid_text(id, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        return plugin::ApplySettings(pluginText(id));
    });
}
