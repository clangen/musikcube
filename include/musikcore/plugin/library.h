#ifndef MUSIKCORE_PLUGIN_LIBRARY_H
#define MUSIKCORE_PLUGIN_LIBRARY_H

#include <musikcore/plugin/library-operation.h>

#define MC_PLUGIN_CAPABILITY_LIBRARY "org.musikcube.library"

/* the producer owns the result through callback return. */
typedef void (MC_CALL* mc_library_reply_fn)(void* user_data, const mc_library_result* result);

/* operations on one open library. each successful create owns one instance. */
typedef struct mc_library_vtable {
    /* available bytes. initialize with MC_LIBRARY_VTABLE_DEFAULT. */
    uint32_t struct_size;
    /* release the quiesced instance. */
    void (MC_CALL* destroy)(void* instance);
    /* copy borrowed inputs before returning. accepted requests complete exactly once,
       possibly inline. rejected requests have no callback. IDs are instance scoped. */
    mc_result (MC_CALL* submit_operation)(void* instance, mc_request_id id, const mc_library_request* request,
        mc_library_reply_fn completion, void* user_data);
    /* request cancellation. a completion already in flight may win. */
    void (MC_CALL* cancel)(void* instance, mc_request_id id);
    /* stop workers and settle accepted submissions before returning. */
    void (MC_CALL* quiesce)(void* instance);
} mc_library_vtable;

#define MC_LIBRARY_VTABLE_DEFAULT { sizeof(mc_library_vtable), NULL, NULL, NULL, NULL }

/* a plugin registers this immutable table under MC_PLUGIN_CAPABILITY_LIBRARY.
   the module owns the table for the registry session. */
typedef struct mc_library_factory {
    /* available bytes. initialize with MC_LIBRARY_FACTORY_DEFAULT. */
    uint32_t struct_size;
    /* plugin-owned state passed to create. may be null for a stateless factory. */
    void* context;
    /* immutable method table shared by instances from this factory. */
    const mc_library_vtable* instance_api;
    /* config_id and provider-specific UTF-8 settings are borrowed for this call.
       publish the instance only on success. failed creates clean up internally. */
    mc_result (MC_CALL* create)(void* context, mc_string_view config_id, mc_string_view settings, void** instance);
} mc_library_factory;

#define MC_LIBRARY_FACTORY_DEFAULT { sizeof(mc_library_factory), NULL, NULL, NULL }

#endif
