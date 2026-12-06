#pragma once

#include <musikcore/common/Contract.h>
#include <musikcore/common/DeleteDefaults.h>

#include <musikcore/plugin.h>
#include <musikcore/plugin/decoder.h>
#include <musikcore/plugin/tag.h>
#include <musikcore/plugin/indexer.h>
#include <musikcore/plugin/dsp.h>
#include <musikcore/plugin/playback-remote.h>
#include <musikcore/plugin/analyzer.h>
#include <musikcore/plugin/encoder.h>
#include <musikcore/plugin/output.h>
#include <musikcore/plugin/visualizer.h>
#include <musikcore/plugin/settings.h>
#include "PluginModule.h"
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <tuple>
#include <utility>
#include <vector>

namespace musik { namespace core { namespace ffi {

    /* owns C plugins for one engine session and records their features.
    construct, Initialize, and Shutdown on the same thread. initialization scans
    one directory once; create a new registry for another session.
    before Shutdown, stop/join all plugin users and destroy their instances;
    shutdown synchronously calls plugin cleanup and closes DLL handles.
    capability views do not extend this session's lifetime. feature calls may
    use workers during the session. reentering this session's lifecycle from
    its calls/callbacks is fatal; independent sessions remain usable.
    the registry cannot be copied or moved. */
    class PluginRegistry {
    public:
        using Selection = std::function<bool(const std::string& filename)>;

        /* copies borrow the same C table. finish calls and destroy instances before
        `Shutdown()` unloads the module. `Invoke()` guards against lifecycle reentry. */
        template<typename T> class Capability {
        public:
            Capability() = default;

            /* reports whether lookup found the table. */
            explicit operator bool() const noexcept { return this->api != nullptr; }

            const mc_plugin_host* Host() const noexcept { return this->host; }
            PluginCallState& Calls() const { return *this->calls; }

            /* all factories start with the same host and main-thread dispatcher. */
            mc_plugin_services Services() const {
                musik::contract::Assert(this->host && this->host->dispatch && this->host->dispatch->for_instance,
                    "plugin factory requires instance dispatch");
                mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
                services.host = this->host;
                services.instance_dispatch = this->host->dispatch;
                return services;
            }

            /* an operation can reset the view through which it was called. */
            mc_result Invoke(const std::function<mc_result(const T&)>& operation) const {
                if (!this->api || !operation) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                const auto* api = this->api;
                PluginCallState::Scope scope(*this->calls);
                return operation(*api);
            }

            /* required callbacks must return normally while their session is active. */
            template<typename Callback> void InvokeCallback(const char* diagnostic, Callback&& callback) const noexcept {
                static_assert(std::is_void_v<decltype(callback(*this->api))>);
                musik::contract::Assert(this->api, "required callback has no plugin capability");
                PluginCallState::Scope scope(*this->calls);
                try {
                    callback(*this->api);
                }
                catch (...) {
                    musik::contract::Assert(false, diagnostic);
                }
            }

        private:
            friend class PluginRegistry;

            explicit Capability(const PluginModule& module)
            : host(&module.Host()), calls(&module.Calls()) {
                if (const auto table = module.FindCapability(CapabilityId<T>())) {
                    this->api = static_cast<const T*>(table->api);
                }
            }

            const T* api = nullptr;
            const mc_plugin_host* host = nullptr;
            PluginCallState* calls = nullptr;
        };

        template<typename... Tables> struct Provider {
            std::string id;
            std::string name;
            std::tuple<Capability<Tables>...> capabilities;
        };

        MUSIK_DELETE_COPY_AND_MOVE(PluginRegistry);

        /* logging may run on provider workers; consume text during the call
        and synchronize mutable state owned by the supplied sink. */
        explicit PluginRegistry(runtime::Dispatcher& mainDispatcher, PluginLogger logger = {});

        ~PluginRegistry();

        /* scan once in filename order and initialize selected plugins. selection
        receives the UTF-8 basename before opening the binary. false catalogs only its filename. missing
        directories succeed empty. candidate failures are logged and skipped;
        directory/session failures return an error and close the failed session.
        invalid arguments leave an uninitialized registry unchanged. */
        mc_result Initialize(const std::string& directory, const Selection& select = {});

        std::vector<PluginInfo> ListPlugins() const;

        std::optional<std::string> FindPluginName(std::string_view pluginId) const;

        template<typename T> Capability<T> Find(std::string_view pluginId) const {
            std::lock_guard lock(this->mutex);
            if (this->phase == Phase::Running) {
                for (const auto& module : this->plugins) {
                    if (module->HasId(pluginId)) {
                        return Capability<T>(*module);
                    }
                }
            }
            return {};
        }

        /* return one row per module providing any requested table. collect tables together
        so a module that supports several families can share one set of host services. */
        template<typename... Tables> std::vector<Provider<Tables...>> ListCapabilities() const {
            std::vector<Provider<Tables...>> result;
            std::lock_guard lock(this->mutex);
            if (this->phase == Phase::Running) {
                for (const auto& module : this->plugins) {
                    auto tables = std::tuple { Capability<Tables>(*module)... };
                    if ((std::get<Capability<Tables>>(tables) || ...)) {
                        auto info = module->Describe();
                        result.push_back({
                            .id = std::move(info.id),
                            .name = std::move(info.name),
                            .capabilities = std::move(tables),
                        });
                    }
                }
            }
            return result;
        }

        /* full engine teardown checks reentry before destroying its services. */
        void AssertCanShutdown() const;

        /* callers first stop workers and destroy instances. unload completes before return. */
        mc_result Shutdown();

    private:
        enum class Phase { Created, Initializing, Running, Stopping, Stopped };

        /* keep the supported type-to-ID mapping closed: adding a family also
        requires its registration validator before callers can retrieve it. */
        template<typename T> static constexpr const char* CapabilityId() {
            if constexpr (std::is_same_v<T, mc_configuration_api>) {
                return MC_PLUGIN_CAPABILITY_CONFIGURATION;
            }
            else if constexpr (std::is_same_v<T, mc_stream_factory>) {
                return MC_PLUGIN_CAPABILITY_STREAM;
            }
            else if constexpr (std::is_same_v<T, mc_tag_reader_factory>) {
                return MC_PLUGIN_CAPABILITY_TAG_READER;
            }
            else if constexpr (std::is_same_v<T, mc_indexer_source_factory>) {
                return MC_PLUGIN_CAPABILITY_INDEXER_SOURCE;
            }
            else if constexpr (std::is_same_v<T, mc_encoder_factory>) {
                return MC_PLUGIN_CAPABILITY_ENCODER;
            }
            else if constexpr (std::is_same_v<T, mc_decoder_factory>) {
                return MC_PLUGIN_CAPABILITY_DECODER;
            }
            else if constexpr (std::is_same_v<T, mc_dsp_factory>) {
                return MC_PLUGIN_CAPABILITY_DSP;
            }
            else if constexpr (std::is_same_v<T, mc_playback_remote_factory>) {
                return MC_PLUGIN_CAPABILITY_PLAYBACK_REMOTE;
            }
            else if constexpr (std::is_same_v<T, mc_analyzer_factory>) {
                return MC_PLUGIN_CAPABILITY_ANALYZER;
            }
            else if constexpr (std::is_same_v<T, mc_visualizer_factory>) {
                return MC_PLUGIN_CAPABILITY_VISUALIZER;
            }
            else {
                static_assert(std::is_same_v<T, mc_output_factory>, "unsupported plugin factory type");
                return MC_PLUGIN_CAPABILITY_OUTPUT;
            }
        }

        mc_result ValidateCallingThread() const;
        mc_result Discover(const std::string& directory, const Selection& select);
        mc_result Load(const std::string& filename, mc_error** error, const Selection& select);
        void LogLoadFailure(const std::string& filename, mc_result status, const std::string& message) const;

        PluginLogger logger;
        runtime::Dispatcher& mainDispatcher;
        mutable PluginCallState calls;
        mutable std::mutex mutex;
        Phase phase = Phase::Created;
        std::vector<std::unique_ptr<PluginModule>> plugins;
        std::vector<PluginInfo> descriptions;
    };

} } }
