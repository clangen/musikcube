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
#include <stdexcept>
#include <atomic>
#include <musikcore/context.h>
#include "PluginRuntime.h"
#include "PluginMediaService.h"
#include "PluginPlaybackRemotes.h"
#include <musikcore/api-impl/plugin/AudioScratchBuffers.h>
#include <string_view>
#include "../common/error.h"
#include "../common/primitives.h"
#include <musikcore/api-impl/sdk/settings-shape.h>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <thread>
#include <musikcore/common/Filesystem.h>
#include <musikcore/api-impl/plugin/PluginRegistry.h>

#include <musikcore/debug.h>
#include <musikcore/common/Contract.h>
#include <musikcore/support/Common.h>
#include <musikcore/audio/Dsp.h>
#include <musikcore/audio/Outputs.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/message.hpp>
#include <musikcore/support/Messages.h>

using namespace musik;
using namespace musik::core;
using namespace musik::core::audio;
using namespace musik::core::runtime;
using namespace musik::core::sdk;

static musik::core::plugin::PluginPlaybackRemotes* playbackRemotes = nullptr;
static std::mutex playbackRemotesMutex;
static std::thread::id playbackRemotesOwner;
static std::thread::id pluginSessionOwner;

static IMessageQueue* messageQueue = nullptr;
static std::unique_ptr<musik::core::ffi::PluginRegistry> pluginRegistry;
static std::unique_ptr<musik::core::plugin::PluginMediaService> mediaHost;

namespace musik { namespace core { namespace plugin {

    void BroadcastEqualizerUpdated() {
        if (::messageQueue) {
            ::messageQueue->Broadcast(Message::Create(nullptr, message::EqualizerUpdated));
        }
    }

    mc_result ValidateCallingThread() {
        std::lock_guard lock(playbackRemotesMutex);
        if (pluginSessionOwner == std::thread::id {}) {
            return MC_ERROR_UNSUPPORTED;
        }
        return pluginSessionOwner == std::this_thread::get_id() ? MC_OK : MC_ERROR_WRONG_THREAD;
    }

    mc_result ApplySettings(std::string_view pluginId) {
        PluginPlaybackRemotes* remotes;
        {
            std::lock_guard lock(playbackRemotesMutex);
            if (pluginSessionOwner == std::thread::id {}) {
                return MC_OK;
            }
            const auto caller = std::this_thread::get_id();
            if (pluginSessionOwner != caller || (playbackRemotes && playbackRemotesOwner != caller)) {
                return MC_ERROR_WRONG_THREAD;
            }
            remotes = playbackRemotes;
        }
        if (remotes) {
            const auto result = remotes->Reload(pluginId);
            if (result != MC_OK && result != MC_ERROR_UNSUPPORTED) {
                return result;
            }
        }
        if (outputs::SelectedOutput()->Id() == pluginId) {
            return mc_output_reload();
        }
        return MC_OK;
    }

    void BindPluginPlaybackRemotes(PluginPlaybackRemotes& remotes) {
        std::lock_guard lock(playbackRemotesMutex);
        musik::contract::Assert(!playbackRemotes, "playback remotes are already bound");
        playbackRemotes = &remotes;
        playbackRemotesOwner = std::this_thread::get_id();
    }

    void UnbindPluginPlaybackRemotes() {
        std::lock_guard lock(playbackRemotesMutex);
        playbackRemotes = nullptr;
        playbackRemotesOwner = {};
    }

    namespace {
        /* discovery can unload a rejected module. allow posts only after every
        module that could supply a callback is guaranteed to stay loaded. */
        std::atomic<mc_context*> dispatchContext { nullptr };

        template<auto Post>
        mc_result MC_CALL postPluginCallback(void* data, mc_dispatch_fn callback, void* userData) {
            auto* context = static_cast<std::atomic<mc_context*>*>(data)->load();
            return context ? Post(context, callback, userData) : MC_ERROR_BUSY;
        }

        const mc_dispatch dispatcher {
            .struct_size = sizeof(mc_dispatch),
            .context = &dispatchContext,
            .post_async = postPluginCallback<mc_context_post_async>,
            .post_sync = postPluginCallback<mc_context_post_sync>,
        };
    }

    void Initialize(const std::string& pluginDirectory, mc_context* context) {
        {
            std::lock_guard lock(playbackRemotesMutex);
            musik::contract::Assert(pluginSessionOwner == std::thread::id {}, "plugin session is already active");
            pluginSessionOwner = std::this_thread::get_id();
        }
        /* keep the first validated directory for later sessions that omit it. */
        static std::string selectedDirectory;
        auto directory = pluginDirectory.empty()
            ? (selectedDirectory.empty() ? GetPluginDirectory() : selectedDirectory)
            : pluginDirectory;
        const auto path = musik::core::sdk::fs::pathFromUtf8(directory);
        if (!pluginDirectory.empty() && !std::filesystem::is_directory(path)) {
            throw std::invalid_argument("Plugin directory does not exist");
        }
        directory = musik::core::sdk::fs::pathToUtf8(std::filesystem::weakly_canonical(path));
        if (!selectedDirectory.empty() && selectedDirectory != directory) {
            throw std::invalid_argument("Plugins have already been discovered in another directory");
        }
        selectedDirectory = directory;

        pluginRegistry = std::make_unique<musik::core::ffi::PluginRegistry>(
            [](mc_log_level level, mc_string_view tag, mc_string_view text) {
                mc_log_write(level, tag, text);
            }, context ? &dispatcher : nullptr);
        const auto settings = Settings::ForComponent(prefs::components::Plugins);
        const auto status = pluginRegistry->Initialize(directory, [&](const std::string& filename) {
            return settings->GetBool(filename, true);
        });
        if (status != MC_OK) {
            throw std::runtime_error("Could not initialize C plugin registry: " + std::to_string(status));
        }
        dispatchContext.store(context);
        mediaHost = std::make_unique<PluginMediaService>(*pluginRegistry);
    }

    void BindServices(IMessageQueue* queue) {
        ::messageQueue = queue;
    }

    const mc_plugin_media_service& Media() {
        return mediaHost->Api();
    }

    const mc_plugin_audio_scratch_service& AudioScratch() {
        return ffi::audio_scratch_buffers::Host();
    }

    /* finish independent teardown phases even when one phase fails. */
    template<typename Work>
    static void cleanup(Work&& work, bool& failure) noexcept {
        try {
            work();
        }
        catch (...) {
            /* retain the failure, not an exception owned by provider code. */
            failure = true;
        }
    }

    std::vector<ffi::PluginInfo> ListPlugins() {
        if (!pluginRegistry) {
            return {};
        }
        return pluginRegistry->ListPlugins();
    }

    std::vector<std::shared_ptr<audio::Dsp>> CreateDsps() {
        return mediaHost ? mediaHost->CreateDsps() : std::vector<std::shared_ptr<audio::Dsp>>();
    }

    std::optional<std::string> FindPluginName(std::string_view id) {
        return pluginRegistry ? pluginRegistry->FindPluginName(id) : std::nullopt;
    }

    template<typename T>
    static ffi::PluginRegistry::Capability<T> findCapability(std::string_view pluginId) {
        return pluginRegistry ? pluginRegistry->Find<T>(pluginId) : ffi::PluginRegistry::Capability<T>();
    }

    ffi::PluginRegistry::Capability<mc_playback_remote_factory> FindPlaybackRemoteFactory(std::string_view pluginId) {
        return findCapability<mc_playback_remote_factory>(pluginId);
    }

    std::vector<ffi::PluginRegistry::Provider<mc_output_factory>> ListOutputCapabilities() {
        return pluginRegistry ? pluginRegistry->ListCapabilities<mc_output_factory>()
            : std::vector<ffi::PluginRegistry::Provider<mc_output_factory>>();
    }

    std::vector<ffi::PluginRegistry::Provider<mc_visualizer_factory>> ListVisualizerCapabilities() {
        return pluginRegistry ? pluginRegistry->ListCapabilities<mc_visualizer_factory>()
            : std::vector<ffi::PluginRegistry::Provider<mc_visualizer_factory>>();
    }

    ffi::PluginRegistry::Capability<mc_analyzer_factory> FindAnalyzerFactory(std::string_view pluginId) {
        return findCapability<mc_analyzer_factory>(pluginId);
    }

    ffi::PluginRegistry::Capability<mc_tag_reader_factory> FindTagReaderFactory(std::string_view pluginId) {
        return findCapability<mc_tag_reader_factory>(pluginId);
    }

    ffi::PluginRegistry::Capability<mc_indexer_source_factory> FindIndexerSourceFactory(std::string_view pluginId) {
        return findCapability<mc_indexer_source_factory>(pluginId);
    }

    ffi::PluginRegistry::Capability<mc_dsp_factory> FindDspFactory(std::string_view pluginId) {
        return findCapability<mc_dsp_factory>(pluginId);
    }

    ffi::PluginRegistry::Capability<mc_configuration_api> FindConfiguration(std::string_view pluginId) {
        return findCapability<mc_configuration_api>(pluginId);
    }

    static mc_result MC_CALL readInteger(void* context, const mc_integer_setting* setting, int32_t* value) {
        if (!setting || !value || !ffi::valid_text(setting->key, false) ||
            setting->default_value < setting->minimum || setting->default_value > setting->maximum)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return ffi::exception_barrier(nullptr, [&] {
            const std::string key(setting->key.data, setting->key.length);
            const auto saved = static_cast<Settings*>(context)->GetInt(key, setting->default_value);
            *value = saved >= setting->minimum && saved <= setting->maximum ? saved : setting->default_value;
            return MC_OK;
        });
    }

    static mc_result MC_CALL readBoolean(void* context, mc_string_view key, bool fallback, bool* value) {
        if (!value || !ffi::valid_text(key, false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return ffi::exception_barrier(nullptr, [&] {
            *value = static_cast<Settings*>(context)->GetBool(std::string(key.data, key.length), fallback);
            return MC_OK;
        });
    }

    static mc_result MC_CALL readNumber(void* context, mc_string_view key, double fallback, double* value) {
        if (!value || !std::isfinite(fallback) || !ffi::valid_text(key, false)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return ffi::exception_barrier(nullptr, [&] {
            const auto saved = static_cast<Settings*>(context)->GetDouble(std::string(key.data, key.length), fallback);
            *value = std::isfinite(saved) ? saved : fallback;
            return MC_OK;
        });
    }

    static mc_result MC_CALL readText(
        void* context, mc_string_view key, mc_string_view fallback, mc_setting_text_fn read, void* userData) {
        if (!read || !ffi::valid_text(key, false) || !ffi::valid_text(fallback)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return ffi::exception_barrier(nullptr, [&] {
            const std::string keyText(key.data, key.length);
            const std::string fallbackText(fallback.data ? fallback.data : "", fallback.length);
            const auto value = static_cast<Settings*>(context)->GetString(keyText, fallbackText);
            read(userData, { value.data(), value.size() });
            return MC_OK;
        });
    }

    static mc_result MC_CALL writeValues(void* context, const mc_setting_entry* entries, size_t count) {
        if (!ffi::valid_setting_entries(entries, count)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!count) {
            return MC_OK;
        }
        return ffi::exception_barrier(nullptr, [&] {
            auto values = nlohmann::json::object();
            for (size_t i = 0; i < count; ++i) {
                values[std::string(entries[i].key.data, entries[i].key.length)] =
                    Settings::EncodeValue(entries[i].value);
            }
            return static_cast<Settings*>(context)->SetValues(values, true) ? MC_OK : MC_ERROR_IO;
        });
    }

    mc_plugin_settings_service SettingsService(const std::string& pluginName) {
        return {
            .struct_size = sizeof(mc_plugin_settings_service),
            .context = Settings::ForPlugin(pluginName).get(),
            .read_integer = readInteger,
            .read_boolean = readBoolean,
            .read_number = readNumber,
            .read_text = readText,
            .write_values = writeValues,
        };
    }

    void ValidateShutdown() {
        if (pluginRegistry) {
            pluginRegistry->AssertCanShutdown();
        }
    }

    void UnbindServices() {
        musik::core::plugin::ValidateShutdown();
        ::messageQueue = nullptr;
    }

    void Shutdown() {
        musik::core::plugin::ValidateShutdown();
        bool failure = false;
        cleanup(
            [] {
                Settings::SavePluginSettings();
            },
            failure);
        /* workers have stopped, so cached factories can release provider state. */
        dispatchContext.store(nullptr);
        mediaHost.reset();
        musik::contract::Assert(audio::Output::InstanceCount() == 0,
            "output instances must be destroyed before plugin unload");
        cleanup([] {
            if (pluginRegistry) {
                const auto status = pluginRegistry->Shutdown();
                pluginRegistry.reset();
                if (status != MC_OK) {
                    throw std::runtime_error("C provider shutdown failed");
                }
            }
        }, failure);

        {
            std::lock_guard lock(playbackRemotesMutex);
            pluginSessionOwner = {};
        }
        if (failure) {
            throw std::runtime_error("Plugin service shutdown failed");
        }
    }

} } }
