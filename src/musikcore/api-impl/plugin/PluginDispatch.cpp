#include "PluginModule.h"
#include <musikcore/api-impl/common/error.h>
#include <musikcore/common/Contract.h>
#include <musikcore/runtime/Dispatcher.h>
#include <utility>

namespace musik { namespace core { namespace ffi {

    PluginDispatch::PluginDispatch(runtime::Dispatcher& mainDispatcher, PluginCallState& calls, size_t commandLimit)
    : mainDispatcher(mainDispatcher)
    , calls(calls)
    , commandLimit(commandLimit) {
        this->table.context = this;
        this->table.post_async = Post;
        this->table.post_sync = Call;
        this->table.for_instance = [](void* context, void* instance) {
            return mc_plugin_dispatch {
                .struct_size = sizeof(mc_plugin_dispatch),
                .context = context,
                .instance = instance,
                .post_async = PostInstance,
                .post_sync = CallInstance,
            };
        };
    }

    /* keep the module active while a queued callback runs. copy the arguments
       at submission so an instance's dispatch table can go out of scope. */
    static auto pluginCallback(PluginCallState& calls, auto callback, auto... args) {
        return [&calls, callback, args...] {
            PluginCallState::Scope active(calls);
            return exception_barrier(nullptr, [&] { return callback(args...); });
        };
    }

    mc_result MC_CALL PluginDispatch::Post(void* context, mc_dispatch_fn callback, void* data) {
        if (!context || !callback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        auto& self = *static_cast<PluginDispatch*>(context);
        return exception_barrier(nullptr, [&] {
            auto run = pluginCallback(self.calls, callback, data);
            return self.mainDispatcher.Post(std::move(run), &self);
        });
    }

    mc_result MC_CALL PluginDispatch::Call(void* context, mc_dispatch_fn callback, void* data) {
        if (!context || !callback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        auto& self = *static_cast<PluginDispatch*>(context);
        return exception_barrier(nullptr, [&] {
            auto run = pluginCallback(self.calls, callback, data);
            return self.mainDispatcher.Call(std::move(run), {}, &self);
        });
    }

    mc_result PluginDispatch::PostCommand(std::function<void(bool stopped)> command) {
        auto run = [this, command = std::move(command)] {
            PluginCallState::Scope active(this->calls);
            try {
                command(this->stop.stop_requested());
            }
            catch (...) {
                musik::contract::Assert(false, "plugin command completion threw");
            }
        };
        return this->mainDispatcher.Queue()->PostCommand(this, std::move(run), this->commandLimit);
    }

    mc_result MC_CALL PluginDispatch::PostInstance(
        const mc_plugin_dispatch* dispatch, mc_plugin_dispatch_fn callback, void* data)
    {
        if (!dispatch || dispatch->struct_size < sizeof(mc_plugin_dispatch) ||
            !dispatch->context || !dispatch->instance || !callback)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        auto& module = *static_cast<PluginDispatch*>(dispatch->context);
        return exception_barrier(nullptr, [&] {
            auto run = pluginCallback(module.calls, callback, dispatch->instance, data);
            return module.mainDispatcher.Post(std::move(run), &module);
        });
    }

    mc_result MC_CALL PluginDispatch::CallInstance(
        const mc_plugin_dispatch* dispatch, mc_plugin_dispatch_fn callback, void* data)
    {
        if (!dispatch || dispatch->struct_size < sizeof(mc_plugin_dispatch) ||
            !dispatch->context || !dispatch->instance || !callback)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        auto& module = *static_cast<PluginDispatch*>(dispatch->context);
        return exception_barrier(nullptr, [&] {
            auto run = pluginCallback(module.calls, callback, dispatch->instance, data);
            return module.mainDispatcher.Call(std::move(run), {}, &module);
        });
    }

} } }
