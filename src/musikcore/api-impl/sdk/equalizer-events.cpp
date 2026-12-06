#include "context-internal.h"

void musik::core::ffi::publish_equalizer_event(mc_context& context) {
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        if (context.mainDispatcher->IsStopping() || !context.equalizer.callback) {
            return;
        }
        context.equalizer.pending = true;
    }
    context.mainDispatcher->Queue()->Wake();
}

mc_result MC_CALL mc_context_set_equalizer_changed_callback(
    mc_context* context, mc_equalizer_changed_fn callback, void* data)
{
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->mainDispatcher->Call([&] {
        std::lock_guard<std::mutex> lock(context->mutex);
        context->equalizer.deliverBatch = false;
        context->equalizer.pending = false;
        context->equalizer.callback = callback;
        context->equalizer.userData = callback ? data : nullptr;
        return MC_OK;
    });
}
