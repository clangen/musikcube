#ifndef MUSIKCORE_DISPATCH_H
#define MUSIKCORE_DISPATCH_H

#include <musikcore/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Run on the context dispatcher thread. Blocking posts return this result to the caller. */
typedef mc_result (MC_CALL *mc_dispatch_fn)(void* user_data);

/* receives the bound plugin instance and the data supplied with this post. */
typedef mc_result (MC_CALL *mc_plugin_dispatch_fn)(void* instance, void* user_data);

/* one plugin instance's dispatch table. copy by value. the module owns the
queue and finishes accepted callbacks before unload. */
typedef struct mc_plugin_dispatch {
    /* readable bytes. initialize with mc_plugin_dispatch_for_instance(). */
    uint32_t struct_size;
    /* module dispatch state, shared by instances from the same module. */
    void* context;
    /* instance supplied when binding. keep it alive if the callback uses it. */
    void* instance;
    /* queue callback(instance, user_data) on the main thread. */
    mc_result (MC_CALL* post_async)(const struct mc_plugin_dispatch*, mc_plugin_dispatch_fn callback, void* user_data);
    /* run callback(instance, user_data) on the main thread and return its result. */
    mc_result (MC_CALL* post_sync)(const struct mc_plugin_dispatch*, mc_plugin_dispatch_fn callback, void* user_data);
} mc_plugin_dispatch;

#define MC_PLUGIN_DISPATCH_DEFAULT { sizeof(mc_plugin_dispatch), NULL, NULL, NULL, NULL }

/**
 * Run work on the context thread. Keep callbacks and their data alive until
 * they finish. Use these functions on ordinary application or worker threads.
 * Do not call them from a real-time audio callback.
 */
typedef struct mc_dispatch {
    /** Readable table bytes. */
    uint32_t struct_size;

    /** Host-owned state to pass to both functions. */
    void* context;

    /** Queue a callback from any thread. Accepted callbacks run once, including
     * during shutdown. The callback result is ignored. */
    mc_result (MC_CALL* post_async)(void* context, mc_dispatch_fn callback, void* user_data);

    /** Run inline on the dispatcher or wait on a worker and return the callback
     * result. Never wait while the dispatcher is waiting for this worker. */
    mc_result (MC_CALL* post_sync)(void* context, mc_dispatch_fn callback, void* user_data);
    /* bind the module's dispatcher to a plugin instance. no cleanup is needed. */
    mc_plugin_dispatch (MC_CALL* for_instance)(void* context, void* instance);
} mc_dispatch;

#define MC_DISPATCH_DEFAULT { sizeof(mc_dispatch), NULL, NULL, NULL, NULL }

#ifdef __cplusplus
}
#endif
#endif
