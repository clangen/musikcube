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

#pragma once

#include <musikcore/context.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/library/LibraryService.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <musikcore/api-impl/plugin/PluginRegistry.h>

namespace musik { namespace core { namespace audio { class Dsp; } } }
namespace musik { namespace core { namespace runtime { class Dispatcher; } } }

namespace musik { namespace core { namespace plugin {

    class PluginPlaybackRemotes;

    mc_result Call(const mc_context* context, const std::function<mc_result()>& operation);

    /* Construct the callback inside the C exception boundary. */
    template<class Operation>
    mc_result Call(const mc_context* context, Operation&& operation) {
        return ffi::exception_barrier(nullptr, [&] {
            const std::function<mc_result()> callback(std::forward<Operation>(operation));
            return Call(context, callback);
        });
    }

    void BroadcastEqualizerUpdated(const mc_context& context);
    std::optional<std::string> FindPluginName(std::string_view id);

    void Initialize(const std::string& pluginDirectory, std::shared_ptr<runtime::Dispatcher> mainDispatcher);

    mc_result ApplySettings(const mc_context* context, std::string_view pluginId);

    void BindPluginPlaybackRemotes(PluginPlaybackRemotes& remotes);
    void UnbindPluginPlaybackRemotes();

    const mc_plugin_media_service& Media();
    bool RecognizesAudioExtension(std::string_view uri, std::string_view extension);
    const mc_plugin_audio_scratch_service& AudioScratch();

    std::vector<std::shared_ptr<audio::Dsp>> CreateDsps();

    std::vector<ffi::PluginInfo> ListPlugins();

    ffi::PluginRegistry::Capability<mc_playback_remote_factory> FindPlaybackRemoteFactory(std::string_view pluginId);

    std::vector<ffi::PluginRegistry::Provider<mc_output_factory>> ListOutputCapabilities();
    std::vector<ffi::PluginRegistry::Provider<mc_visualizer_factory>> ListVisualizerCapabilities();

    ffi::PluginRegistry::Capability<mc_analyzer_factory> FindAnalyzerFactory(std::string_view pluginId);

    ffi::PluginRegistry::Capability<mc_tag_reader_factory> FindTagReaderFactory(std::string_view pluginId);
    ffi::PluginRegistry::Capability<mc_indexer_source_factory> FindIndexerSourceFactory(std::string_view pluginId);

    ffi::PluginRegistry::Capability<mc_dsp_factory> FindDspFactory(std::string_view pluginId);

    ffi::PluginRegistry::Capability<mc_configuration_api> FindConfiguration(std::string_view pluginId);

    mc_plugin_settings_service SettingsService(const std::string& pluginName);

    void ValidateShutdown();
    void Shutdown();

} } }
