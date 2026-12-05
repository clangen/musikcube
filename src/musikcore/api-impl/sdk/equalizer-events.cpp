#include "context-internal.h"
#include "../common/error.h"

using namespace musik::core::ffi::dispatch;

void musik::core::ffi::publish_equalizer_event(mc_context& context) {
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        if (context.stopping || !context.equalizer.callback) {
            return;
        }
        context.equalizer.pending = true;
    }
    wake_context(context);
}

mc_result MC_CALL mc_context_set_equalizer_changed_callback(
    mc_context* context, mc_equalizer_changed_fn callback, void* data)
{
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        std::lock_guard<std::mutex> lock(context->mutex);
        if (!is_dispatcher(*context)) {
            return MC_ERROR_WRONG_THREAD;
        }
        if (context->stopping) {
            return MC_ERROR_BUSY;
        }
        ++context->equalizer.generation;
        context->equalizer.pending = false;
        context->equalizer.callback = callback;
        context->equalizer.userData = callback ? data : nullptr;
        return MC_OK;
    });
}
