#pragma once

#include <musikcore/dispatch.h>
#include <stdlib.h>

/* These isolated plugin tests have no event loop. Fail the test if a plugin
   unexpectedly posts work instead of silently dropping the callback. */
static inline mc_result MC_CALL unexpectedModulePost(void* context, mc_dispatch_fn callback, void* data) {
    (void)context;
    (void)callback;
    (void)data;
    abort();
}

static inline mc_result MC_CALL unexpectedInstancePost(
    const mc_plugin_dispatch* dispatch, mc_plugin_dispatch_fn callback, void* data)
{
    (void)dispatch;
    (void)callback;
    (void)data;
    abort();
}

static inline mc_plugin_dispatch MC_CALL bindTestInstance(void* context, void* instance) {
    mc_plugin_dispatch result = {
        sizeof(mc_plugin_dispatch), context, instance, unexpectedInstancePost, unexpectedInstancePost
    };
    return result;
}

static const mc_dispatch testHostDispatch = {
    sizeof(mc_dispatch), NULL, unexpectedModulePost, unexpectedModulePost, bindTestInstance
};
