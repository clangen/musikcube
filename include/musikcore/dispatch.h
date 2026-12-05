#ifndef MUSIKCORE_DISPATCH_H
#define MUSIKCORE_DISPATCH_H

#include <musikcore/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** run on the context dispatcher thread. blocking posts return this result to the caller. */
typedef mc_result (MC_CALL *mc_dispatch_fn)(void* user_data);

/**
 * run work on the context thread. keep callbacks and their data alive until
 * they finish. use these functions on ordinary application or worker threads.
 * do not call them from a real-time audio callback.
 */
typedef struct mc_dispatch {
    /** readable table bytes. */
    uint32_t struct_size;

    /** host-owned state to pass to both functions. */
    void* context;

    /** queue a callback from any thread. accepted callbacks run once, including
     * during shutdown. the callback result is ignored. */
    mc_result (MC_CALL* post_async)(void* context, mc_dispatch_fn callback, void* user_data);

    /** run inline on the dispatcher or wait on a worker and return the callback
     * result. never wait while the dispatcher is waiting for this worker. */
    mc_result (MC_CALL* post_sync)(void* context, mc_dispatch_fn callback, void* user_data);
} mc_dispatch;

#define MC_DISPATCH_DEFAULT { sizeof(mc_dispatch), NULL, NULL, NULL }

#ifdef __cplusplus
}
#endif
#endif
