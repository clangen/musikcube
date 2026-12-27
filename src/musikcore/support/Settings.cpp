//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"

#include <musikcore/support/Settings.h>
#include <musikcore/support/Common.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/api-impl/sdk/settings-shape.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/debug.h>
#include <musikcore/common/ServerSettings.h>
#include <cerrno>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <utility>
#include <musikcore/common/Filesystem.h>

using nlohmann::json;
using namespace musik;
using namespace musik::core;

static const char* TAG = "Settings";
static std::unordered_map<std::string, std::weak_ptr<Settings>> componentCache;
static std::unordered_map<std::string, std::shared_ptr<Settings>> pluginCache;
static std::mutex cacheMutex;

#define CACHE_KEY(name, mode) u8fmt("%s-%d", name.c_str(), mode)

#define FILENAME(x) musik::core::GetDataDirectory() + "/" + x + ".json"

static FILE* openFile(const std::string& fn, const std::string& mode) {
#ifdef WIN32
    std::wstring u16fn = u8to16(fn);
    std::wstring u16mode = u8to16(mode);
    return _wfopen(u16fn.c_str(), u16mode.c_str());
#else
    return fopen(fn.c_str(), mode.c_str());
#endif
}

/* only an absent file permits falling back to older settings. an unreadable
or damaged file must never silently reset a server password. */
static std::optional<json> readSettings(const std::string& component) {
    const auto filename = FILENAME(component);
    std::unique_ptr<FILE, decltype(&fclose)> file(openFile(filename, "rb"), fclose);
    if (!file) {
        if (errno == ENOENT) {
            return std::nullopt;
        }
        return json(json::value_t::discarded);
    }
    auto data = json::parse(file.get(), nullptr, false);
    if (ferror(file.get())) {
        return json(json::value_t::discarded);
    }
    return data;
}

static bool stringToFile(const std::string& fn, const std::string& str) {
    FILE* f = openFile(fn, "wb");

    if (!f) {
        return false;
    }

    const auto written = fwrite(str.data(), 1, str.size(), f);
    const auto closed = fclose(f);
    return written == str.size() && closed == 0;
}

static constexpr auto ServerStore = "plugin_remoteserver";

static std::string pluginFilename(std::string name) {
    if (name == serverprefs::PluginName) {
        return ServerStore;
    }
    name.erase(std::remove_if(name.begin(), name.end(), ::isspace), name.end());
    std::transform(name.begin(), name.end(), name.begin(), ::tolower);
    name = "plugin_" + name; /* filename = nowhitespace(tolower(name)).json */
    return name;
}

void Settings::SavePluginSettings() {
    std::vector<std::shared_ptr<Settings>> stores;
    {
        std::lock_guard lock(cacheMutex);
        stores.reserve(pluginCache.size());
        for (const auto& [name, store] : pluginCache) {
            stores.push_back(store);
        }
    }

    /* Providers keep borrowed setting pointers until their modules unload. */
    for (const auto& store : stores) {
        if (store->mode == ModeAutoSave) {
            store->Save();
        }
    }
}

std::shared_ptr<Settings> Settings::ForPlugin(const std::string& pluginName) {
    std::string name = pluginFilename(pluginName);
    std::lock_guard lock(cacheMutex);

    if (pluginCache.find(name) == pluginCache.end()) {
        pluginCache[name] = std::shared_ptr<Settings>(
            new Settings(name, Settings::ModeAutoSave));
    }

    return pluginCache[name];
}

std::shared_ptr<Settings> Settings::ForComponent(
    const std::string& c, Settings::Mode mode)
{
    std::unique_lock<std::mutex> lock(cacheMutex);

    std::string key = CACHE_KEY(c, mode);

    auto it = componentCache.find(key);
    if (it != componentCache.end()) {
        auto weak = it->second;
        try {
            auto shared = weak.lock();
            if (shared) {
                return shared;
            }
        }
        catch (...) {
            /* unable to lock, let's create a new one... */
        }
    }

    std::shared_ptr<Settings> prefs(new Settings(c, mode));
    componentCache[key] = prefs;
    return prefs;
}

Settings::Settings(const std::string& component, Mode mode) {
    this->mode = mode;
    this->component = component;
    this->Load();
}

Settings::~Settings() {
    if (this->mode == ModeAutoSave) {
        this->Save();
    }
}

namespace {
    int32_t integerValue(const json& value, int32_t fallback) {
        if (value.is_number()) {
            const auto number = value.get<double>();
            if (number >= INT32_MIN && number <= INT32_MAX && std::trunc(number) == number) {
                return static_cast<int32_t>(number);
            }
        }
        return fallback;
    }

    /* internal and plugin preferences remember defaults. application SDK
    reads leave absent keys alone so callers can change their fallback. */
    template<typename T> const json& preference(json& values, const std::string& key, const T& fallback) {
        const auto found = values.find(key);
        if (found != values.end()) {
            return *found;
        }
        if (!values.is_null() && !values.is_object()) {
            static const json missing;
            return missing;
        }
        return values[key] = fallback;
    }
}

bool Settings::GetBool(const std::string& key, bool defaultValue) {
    std::lock_guard lock(this->mutex);
    const auto& value = preference(this->json, key, defaultValue);
    return value.is_boolean() ? value.get<bool>() : defaultValue;
}

int Settings::GetInt(const std::string& key, int defaultValue) {
    std::lock_guard lock(this->mutex);
    return integerValue(preference(this->json, key, defaultValue), defaultValue);
}

double Settings::GetDouble(const std::string& key, double defaultValue) {
    std::lock_guard lock(this->mutex);
    const auto& value = preference(this->json, key, defaultValue);
    return value.is_number() ? value.get<double>() : defaultValue;
}

std::string Settings::GetString(const std::string& key, const std::string& defaultValue) {
    std::unique_lock<std::mutex> lock(this->mutex);
    try {
        auto it = json.find(key);
        if (it == json.end()) {
            json[key] = defaultValue;
            return defaultValue;
        }
        std::string value = it.value();
        if (!value.size() && defaultValue.size()) {
            json[key] = defaultValue;
            return defaultValue;
        }
        return value;
    }
    catch (...) {
        return defaultValue;
    }
}

void Settings::SetBool(const std::string& key, bool value) {
    std::unique_lock<std::mutex> lock(this->mutex);
    json[key] = value;
}

void Settings::SetInt(const std::string& key, int value) {
    std::unique_lock<std::mutex> lock(this->mutex);
    json[key] = value;
}

void Settings::SetDouble(const std::string& key, double value) {
    std::unique_lock<std::mutex> lock(this->mutex);
    json[key] = value;
}

void Settings::SetString(const std::string& key, const char* value) {
    std::unique_lock<std::mutex> lock(this->mutex);
    json[key] = value;
}

bool Settings::SetValues(const nlohmann::json& values, bool persist) {
    std::lock_guard lock(this->mutex);
    auto updated = this->json.is_object() ? this->json : json::object();
    updated.update(values);
    if (persist && (this->mode == ModeReadOnly ||
        !stringToFile(FILENAME(this->component), updated.dump(2))))
    {
        return false;
    }
    this->json.swap(updated);
    return true;
}

void Settings::GetKeys(std::vector<std::string>& target) {
    std::lock_guard lock(this->mutex);
    auto it = json.begin();
    for (; it != json.end(); it++) {
        target.push_back(it.key());
    }
}

bool Settings::HasKey(const std::string& key) {
    return json.find(key) != json.end();
}

void Settings::Remove(const std::string& key) {
    auto it = json.find(key);
    if (it != json.end()) {
        json.erase(it);
    }
}

static bool validServerSettings(const json& values) {
    using namespace serverprefs;
    for (const auto& key : { MetadataEnabled, AudioEnabled, UseIpv6 }) {
        if (values.contains(key) && !values.at(key).is_boolean()) {
            return false;
        }
    }
    for (const auto& key : { MetadataPort, AudioPort }) {
        if (values.contains(key)) {
            const auto port = integerValue(values.at(key), 0);
            if (port < 1 || port > 65535) {
                return false;
            }
        }
    }
    return !values.contains(Password) || values.at(Password).is_string();
}

static void importOutputDevices(json& playback) {
    /* 3.x stored device IDs in each output plugin. an empty 4.x pin is an
    explicit choice to follow the system default, so only fill missing keys. */
    static constexpr std::pair<const char*, const char*> outputs[] {
        { "plugin_alsaoutioutput", "668a75e6-1816-4c75-a361-a9d48906f23f" },
        { "plugin_coreaudioioutput", "7277a19f-a5f7-4123-ac2d-c36273097b72" },
        { "plugin_directsoundioutput", "731ad687-c52d-47b0-90b4-5483399640b5" },
        { "plugin_pipewireioutput", "ab79e0f2-53d8-4774-ad00-266a30c50427" },
        { "plugin_pulseaudioioutput", "67c7e90b-5123-41c0-b03a-838ecd6cb8b5" },
        { "plugin_sndioioutput", "13903ab8-b387-4de9-86e3-14ba22057dcd" },
        { "plugin_wasapiioutput", "871cb3c2-0002-49cd-9410-5207cb3cfd4a" },
    };
    for (const auto& [store, id] : outputs) {
        const auto key = std::string("output_device_") + id;
        if (!playback.contains(key)) {
            const auto old = readSettings(store);
            if (old && old->contains("device_id") && old->at("device_id").is_string()) {
                playback[key] = old->at("device_id");
            }
        }
    }
}

void Settings::Load() {
    auto data = readSettings(this->component);
    const bool server = this->component == ServerStore;
    if (!data && server) {
        data = readSettings("plugin_musikcubeserver(wss,http)");
    }
    if (!data && this->component == "plugin_supereq") {
        data = readSettings("plugin_supereqidsp");
    }

    if (server && data && (!data->is_object() || !validServerSettings(*data))) {
        debug::error(TAG, "cannot read server settings, leaving both servers disabled and settings untouched");
        this->json = { { serverprefs::MetadataEnabled, false }, { serverprefs::AudioEnabled, false } };
        this->mode = ModeReadOnly;
        return;
    }
    if (data && data->is_discarded()) {
        debug::error(TAG, u8fmt("error loading %s.json", this->component.c_str()).c_str());
    }
    this->json = data && data->is_object() ? std::move(*data) : json::object();
    if (this->component == prefs::components::Playback) {
        importOutputDevices(this->json);
    }
}

void Settings::Save() {
    if (this->mode == ModeReadOnly) {
        throw std::runtime_error("cannot save a ModeReadOnly Setting!");
    }
    this->Flush();
}

bool Settings::Flush() {
    std::lock_guard lock(this->mutex);
    if (this->mode == ModeReadOnly) {
        return false;
    }
    return stringToFile(FILENAME(this->component), this->json.dump(2));
}

namespace {
    std::shared_ptr<Settings> settingStore(mc_settings_scope scope) {
        if (scope == MC_SETTINGS_APPLICATION) {
            static const auto settings = Settings::ForComponent(prefs::components::Settings);
            return settings;
        }

        static const auto session = Settings::ForComponent(prefs::components::Session);
        return session;
    }

    std::string settingText(mc_string_view view) {
        return std::string(view.data ? view.data : "", view.length);
    }

}

json Settings::EncodeValue(const mc_setting_value& value) {
    switch (value.type) {
        case MC_SETTING_BOOLEAN:
            return value.data.boolean;
        case MC_SETTING_INTEGER:
            return value.data.integer;
        case MC_SETTING_NUMBER:
            return value.data.number;
        case MC_SETTING_TEXT:
            return settingText(value.data.text);
    }
    return nullptr;
}

mc_setting_value Settings::ReadValue(const std::string& key, mc_setting_value value, std::string& text) {
    std::lock_guard lock(this->mutex);
    const auto found = this->json.find(key);
    if (found == this->json.end()) {
        return value;
    }

    switch (value.type) {
        case MC_SETTING_BOOLEAN:
            if (found->is_boolean()) {
                value.data.boolean = found->get<bool>();
            }
            break;
        case MC_SETTING_INTEGER:
            value.data.integer = integerValue(*found, value.data.integer);
            break;
        case MC_SETTING_NUMBER:
            if (found->is_number()) {
                value.data.number = found->get<double>();
            }
            break;
        case MC_SETTING_TEXT:
            if (found->is_string()) {
                text = found->get_ref<const std::string&>();
                if (!text.empty()) {
                    value.data.text = {
                        .data = text.data(),
                        .length = text.size(),
                    };
                }
            }
            break;
    }
    return value;
}

struct mc_settings_store {
    std::shared_ptr<Settings> settings;
};

mc_result MC_CALL mc_settings_open_named(const char* name, mc_settings_store** store) {
    if (!store || *store) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!ffi::valid_store_name(name)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        std::error_code ec;
        std::filesystem::create_directories(sdk::fs::pathFromUtf8(GetDataDirectory()) / "apps", ec);
        if (ec) {
            return MC_ERROR_IO;
        }
        auto settings = Settings::ForComponent(std::string("apps/") + name, Settings::ModeReadWrite);
        *store = new mc_settings_store{std::move(settings)};
        return MC_OK;
    });
}

mc_result MC_CALL mc_settings_open(mc_settings_scope scope, mc_settings_store** store) {
    if (!store || *store) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!ffi::valid_setting_scope(scope)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        *store = new mc_settings_store{settingStore(scope)};
        return MC_OK;
    });
}

void MC_CALL mc_settings_close(mc_settings_store** store) {
    if (store) {
        delete *store;
        *store = nullptr;
    }
}

mc_result MC_CALL mc_settings_store_read(mc_settings_store* store, const char* key,
    const mc_setting_value* fallback, mc_setting_read_fn read, void* data)
{
    if (!store || !ffi::valid_setting_key(key) || !read ||
        !fallback || !ffi::valid_setting_value(*fallback))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return ffi::exception_barrier(nullptr, [&] {
        std::string text;
        const auto value = store->settings->ReadValue(key, *fallback, text);
        read(data, &value);
        return MC_OK;
    });
}

mc_result MC_CALL mc_settings_store_write(mc_settings_store* store, const mc_setting_entry* entries, size_t count) {
    if (!store || !ffi::valid_setting_entries(entries, count)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!count) {
        return MC_OK;
    }

    return ffi::exception_barrier(nullptr, [&] {
        auto values = json::object();
        for (size_t i = 0; i < count; ++i) {
            values[entries[i].key] = Settings::EncodeValue(entries[i].value);
        }
        store->settings->SetValues(values);
        return MC_OK;
    });
}

mc_result MC_CALL mc_settings_store_save(mc_settings_store* store) {
    if (!store) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        return store->settings->Flush() ? MC_OK : MC_ERROR_IO;
    });
}

mc_result MC_CALL mc_settings_store_list_keys(mc_settings_store* store, mc_setting_key_fn read, void* data) {
    if (!store || !read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        std::vector<std::string> keys;
        store->settings->GetKeys(keys);
        for (const auto& key : keys) {
            read(data, key.c_str());
        }
        return MC_OK;
    });
}

mc_result MC_CALL mc_settings_read(mc_settings_scope scope, const char* key,
    const mc_setting_value* fallback, mc_setting_read_fn read, void* data) {
    if (!ffi::valid_setting_scope(scope)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        mc_settings_store store{settingStore(scope)};
        return mc_settings_store_read(&store, key, fallback, read, data);
    });
}

mc_result MC_CALL mc_settings_write(mc_settings_scope scope, const mc_setting_entry* entries, size_t count) {
    if (!ffi::valid_setting_scope(scope)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        mc_settings_store store{settingStore(scope)};
        return mc_settings_store_write(&store, entries, count);
    });
}

mc_result MC_CALL mc_settings_save(mc_settings_scope scope) {
    if (!ffi::valid_setting_scope(scope)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        mc_settings_store store{settingStore(scope)};
        return mc_settings_store_save(&store);
    });
}

mc_result MC_CALL mc_settings_list_keys(mc_settings_scope scope, mc_setting_key_fn read, void* data) {
    if (!ffi::valid_setting_scope(scope)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        mc_settings_store store{settingStore(scope)};
        return mc_settings_store_list_keys(&store, read, data);
    });
}
