#pragma once

#include <musikcore/settings.h>
#include <musikcore/api-impl/common/primitives.h>

#include <utf8.h>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string_view>

namespace musik { namespace core { namespace ffi {
    inline constexpr char LibrarySettingsStore[] = "libraries";

    inline bool valid_setting_scope(mc_settings_scope scope) {
        return scope == MC_SETTINGS_APPLICATION || scope == MC_SETTINGS_SESSION;
    }

    inline bool valid_store_name(const char* name) {
        if (!name) {
            return false;
        }
        size_t length = 0;
        while (length <= 96 && name[length]) {
            ++length;
        }
        if (length == 0 || length > 96) {
            return false;
        }
        const std::string_view id(name, length);
        const auto alphanumeric = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
        if (!alphanumeric(id.front()) || !alphanumeric(id.back()) || id == "settings" || id == "session" ||
            id == "playback" || id == "playback-session" || id == "plugins" || id.starts_with("plugin_") ||
            id == LibrarySettingsStore || id == "remote-libraries")
        {
            return false;
        }
        for (char c : id) {
            if (!alphanumeric(c) && c != '.' && c != '-' && c != '_') {
                return false;
            }
        }

        /* windows reserves these device names even when followed by a file extension. */
        const auto base = id.substr(0, id.find('.'));
        if (base == "con" || base == "prn" || base == "aux" || base == "nul") {
            return false;
        }
        return !(base.size() == 4 && base[3] >= '0' && base[3] <= '9' &&
            (base.substr(0, 3) == "com" || base.substr(0, 3) == "lpt"));
    }

    inline bool valid_setting_key(const char* key) {
        return key && *key && utf8::is_valid(key, key + std::strlen(key));
    }

    inline bool valid_setting_value(const mc_setting_value& value) {
        switch (value.type) {
            case MC_SETTING_BOOLEAN:
            case MC_SETTING_INTEGER:
                return true;
            case MC_SETTING_NUMBER:
                return std::isfinite(value.data.number);
            case MC_SETTING_TEXT:
                return valid_text(value.data.text) && (!value.data.text.length ||
                    utf8::is_valid(value.data.text.data, value.data.text.data + value.data.text.length));
        }
        return false;
    }

    inline bool valid_setting_entries(const mc_setting_entry* entries, size_t count) {
        constexpr auto maxEntries = std::numeric_limits<std::ptrdiff_t>::max() / sizeof(mc_setting_entry);
        if ((count && !entries) || count > maxEntries) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            if (!valid_setting_key(entries[i].key) || !valid_setting_value(entries[i].value)) {
                return false;
            }
        }
        return true;
    }
} } }
