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
#include <stop_token>
#include <vector>

namespace musik { namespace core { namespace runtime { class Dispatcher; } } }

namespace musik { namespace core { namespace ffi {

    using PluginLogger = std::function<void(mc_log_level, mc_string_view, mc_string_view)>;

    /* posts to the main queue on behalf of a plugin. an instance that accepts
       service commands sets its queue limit at construction and opens after create. */
    class PluginDispatch {
    public:
        MUSIK_DELETE_COPY_AND_MOVE(PluginDispatch);

        PluginDispatch(runtime::Dispatcher& mainDispatcher, PluginCallState& calls, size_t commandLimit = 0);
        ~PluginDispatch();

        const mc_dispatch& Table() const { return this->table; }
        void Open();
        bool RequestStop();
        std::stop_token StopToken() const { return this->stop.get_token(); }
        void Close();

        /* accepted service commands report cancellation before the host joins plugin workers. */
        mc_result PostCommand(std::function<void(bool stopped)> command);

    private:
        static mc_result MC_CALL Post(void*, mc_dispatch_fn, void*);
        static mc_result MC_CALL Call(void*, mc_dispatch_fn, void*);
        static mc_result MC_CALL PostInstance(const mc_plugin_dispatch*, mc_plugin_dispatch_fn, void*);
        static mc_result MC_CALL CallInstance(const mc_plugin_dispatch*, mc_plugin_dispatch_fn, void*);

        runtime::Dispatcher& mainDispatcher;
        PluginCallState& calls;
        const size_t commandLimit;
        std::stop_source stop;
        mc_dispatch table = MC_DISPATCH_DEFAULT;
    };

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

        static std::unique_ptr<PluginModule> Open(const std::string& filename, runtime::Dispatcher& mainDispatcher,
            PluginLogger logger = {});
        bool IsSameImage(const PluginModule& other) const;
        bool HasId(std::string_view id) const;
        PluginInfo Describe() const;
        PluginCallState& Calls() const { return this->calls; }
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

        explicit PluginModule(const std::string& filename, runtime::Dispatcher& mainDispatcher, PluginLogger logger);

        mc_result ValidateCallingThread() const;

        static void MC_CALL Log(void*, mc_log_level, mc_string_view, mc_string_view) noexcept;
        static mc_result MC_CALL CreateError(void*, mc_result, mc_string_view, mc_error**) noexcept;
        static void MC_CALL DestroyError(void*, mc_error**) noexcept;
        static mc_result MC_CALL Register(void*, const mc_plugin_capability*) noexcept;

        const std::unique_ptr<NativeLibrary> native;
        const PluginLogger logger;
        mutable PluginCallState calls;
        PluginDispatch dispatch;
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
