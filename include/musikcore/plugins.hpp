#ifndef MUSIKCORE_PLUGINS_HPP
#define MUSIKCORE_PLUGINS_HPP

#include <musikcore/context.hpp>
#include <musikcore/plugins.h>
#include <musikcore/settings.hpp>

#include <vector>

namespace musik { namespace core { namespace api {
    /* owned plugin row. a skipped plugin has an empty id, name, and version.
    display its filename and pass that filename to `SetPluginEnabled()`. */
    struct PluginInfo {
        std::string id;
        std::string name;
        std::string version;
        std::string filename;
        bool enabled;
    };

    inline std::vector<PluginInfo> ListPlugins(Context& context) {
        std::vector<PluginInfo> result;
        const auto status = mc_plugins_list(
            context.Get(),
            [](void* data, const mc_plugin_info* plugin) {
                static_cast<std::vector<PluginInfo>*>(data)->push_back(
                    { plugin->id, plugin->name, plugin->version, plugin->filename, plugin->enabled });
            },
            &result);
        if (status != MC_OK) {
            throw Error(status);
        }
        return result;
    }

    inline mc_result SetPluginEnabled(Context& context, std::string_view filename, bool enabled) {
        if (detail::hasEmbeddedNull(filename)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return mc_plugin_set_enabled(context.Get(), std::string(filename).c_str(), enabled);
    }

    inline std::optional<std::vector<SettingField>> ReadPluginSettings(Context& context, std::string_view id) {
        std::vector<SettingField> fields;
        const auto status = mc_plugin_read_settings(
            context.Get(), detail::checkedString(id).c_str(),
            [](void* data, const mc_plugin_setting* setting) {
                SettingField field;
                field.key = setting->key;
                field.minimum = setting->minimum;
                field.maximum = setting->maximum;
                field.precision = setting->precision;
                field.allowEmpty = setting->allow_empty;
                switch (setting->value.type) {
                    case MC_SETTING_BOOLEAN:
                        field.value = setting->value.data.boolean;
                        break;
                    case MC_SETTING_INTEGER:
                        field.value = setting->value.data.integer;
                        break;
                    case MC_SETTING_NUMBER:
                        field.value = setting->value.data.number;
                        break;
                    case MC_SETTING_TEXT:
                        field.value = std::string(AsStringView(setting->value.data.text));
                        break;
                }
                field.choices.reserve(setting->choice_count);
                for (size_t i = 0; i < setting->choice_count; ++i) {
                    field.choices.emplace_back(AsStringView(setting->choices[i]));
                }
                static_cast<std::vector<SettingField>*>(data)->push_back(std::move(field));
            },
            &fields);
        if (status == MC_ERROR_NOT_FOUND || status == MC_ERROR_UNSUPPORTED) {
            return std::nullopt;
        }
        if (status != MC_OK) {
            throw Error(status);
        }
        return fields;
    }

    inline mc_result ApplyPluginSettings(Context& context, std::string_view id) {
        if (detail::hasEmbeddedNull(id)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return mc_plugin_apply_settings(context.Get(), std::string(id).c_str());
    }

    inline mc_result WritePluginSettings(
        Context& context, std::string_view id, const std::vector<mc_setting_entry>& entries)
    {
        if (detail::hasEmbeddedNull(id)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return mc_plugin_write_settings(context.Get(), std::string(id).c_str(), entries.data(), entries.size());
    }

    inline mc_result WritePluginSetting(
        Context& context, std::string_view id, const std::string& key, const SettingValue& value)
    {
        if (detail::hasEmbeddedNull(id) || detail::hasEmbeddedNull(key)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto entry = std::visit([&key](const auto& data) { return Setting(key.c_str(), data); }, value);
        return mc_plugin_write_setting(context.Get(), std::string(id).c_str(), &entry);
    }
} } }

#endif
