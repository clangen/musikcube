#include "context-internal.h"

void musik::core::ffi::publish_equalizer_event(mc_context& context) {
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        auto listeners = context.equalizer.subscribers.Capture();
        if (context.mainDispatcher->IsStopping() || !listeners) {
            return;
        }
        context.equalizer.pending = std::move(listeners);
    }
    context.mainDispatcher->Wake();
}

mc_result MC_CALL mc_equalizer_register_listener(
    mc_context* context, mc_equalizer_changed_fn callback, void* data, mc_subscription** out)
{
    if (!context || !callback || !out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!(context->services & MC_SERVICE_PLUGINS)) {
        return MC_ERROR_UNSUPPORTED;
    }
    return context->mainDispatcher->Call([&] {
        return register_listener(context->equalizer.subscribers, callback, data, out);
    });
}
