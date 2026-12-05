#pragma once

#include "PluginCallState.h"
#include <musikcore/common/DeleteDefaults.h>
#include <musikcore/plugin.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace musik { namespace core { namespace ffi {

    using PluginLogger = std::function<void(mc_log_level, mc_string_view, mc_string_view)>;

    /* copied metadata survives native unload. disabled files are listed by filename alone. */
    struct PluginInfo {
        std::string filename;
        std::string id;
        std::string name;
        std::string version;
        std::string author;
        bool enabled = true;
    };

    class NativeLibrary;

    /* one DLL and its state, owned by the registry for an engine session.
    `Identify()` validates its entry table and `Initialize()` registers its features.
    lifecycle calls stay on the opening thread; feature calls may use workers.
    stop all users and destroy their instances before `Stop()` unloads the DLL.
    lifecycle reentry from this plugin's active call or callback is fatal.
    instances have unique ownership and cannot be copied or moved. */
    class PluginModule {
    public:
        /* snapshot of a registered immutable table, copied for lookup. the table is
        non-owning and remains usable only during this plugin's live session. */
        struct CapabilityTable {
            const void* api;
            uint32_t size;
            uint32_t version;
        };

        MUSIK_DELETE_COPY_AND_MOVE(PluginModule);

        ~PluginModule();

        static std::unique_ptr<PluginModule> Open(const std::string& filename, PluginLogger logger = {},
            const mc_dispatch* dispatch = nullptr);
        bool IsSameImage(const PluginModule& other) const;
        bool HasId(std::string_view id) const;
        PluginInfo Describe() const;
        const mc_plugin_host& Host() const { return this->host; }

        mc_result Identify(mc_error** error = nullptr);
        mc_result Initialize(mc_error** error = nullptr);
        /* return only successfully initialized registrations; absent before
        initialization or after `Stop()`. the snapshot does not extend DLL lifetime. */
        std::optional<CapabilityTable> FindCapability(std::string_view capabilityId) const;
        mc_result Stop();

    private:
        enum class Phase { Opened, Identified, Initializing, Running, Failed, Stopped };

        struct Registration {
            std::string id;
            const void* api;
            uint32_t size;
            uint32_t version;
        };

        explicit PluginModule(const std::string& filename, PluginLogger logger, const mc_dispatch* dispatch);

        mc_result ValidateCallingThread() const;

        static void MC_CALL Log(void*, mc_log_level, mc_string_view, mc_string_view) noexcept;
        static mc_result MC_CALL CreateError(void*, mc_result, mc_string_view, mc_error**) noexcept;
        static void MC_CALL DestroyError(void*, mc_error**) noexcept;
        static mc_result MC_CALL Register(void*, const mc_plugin_capability*) noexcept;

        const std::unique_ptr<NativeLibrary> native;
        const PluginLogger logger;
        mutable PluginCallState calls;
        const mc_plugin_host host;
        mc_plugin_api api {};
        PluginInfo metadata;
        void* pluginContext = nullptr;
        mutable std::mutex mutex;
        Phase phase = Phase::Opened;
        bool needsShutdown = false;
        std::vector<Registration> registrations;
    };

} } }
