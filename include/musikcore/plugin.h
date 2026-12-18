#ifndef MUSIKCORE_PLUGIN_H
#define MUSIKCORE_PLUGIN_H

#include <musikcore/abi.h>
#include <musikcore/log.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Receives the bound plugin instance and the data supplied with this post. */
typedef mc_result (MC_CALL *mc_plugin_dispatch_fn)(void* instance, void* user_data);

/**
 * Post work for one plugin instance. Copy the table by value. The host runs
 * accepted callbacks before unloading the module.
 * @ingroup c_plugin_types
 */
typedef struct mc_plugin_dispatch {
    /** Module dispatch state, shared by instances from the same module. */
    void* context;

    /** Instance supplied when binding. Keep it alive if the callback uses it. */
    void* instance;

    /** Queue callback(instance, user_data) on the main thread. */
    mc_result (MC_CALL* post_async)(const struct mc_plugin_dispatch*, mc_plugin_dispatch_fn callback, void* user_data);

    /** Run callback(instance, user_data) on the main thread and return its result. */
    mc_result (MC_CALL* post_sync)(const struct mc_plugin_dispatch*, mc_plugin_dispatch_fn callback, void* user_data);
} mc_plugin_dispatch;

/** Initial values for an unbound plugin dispatcher. */
#define MC_PLUGIN_DISPATCH_DEFAULT { NULL, NULL, NULL, NULL }

/**
 * Post plugin work to the context dispatcher. The host owns this table.
 * Use it for module callbacks or bind it to a plugin instance with for_instance.
 * Keep callbacks and their data alive until they finish. Do not post from
 * a real-time audio callback.
 * @ingroup c_plugin_types
 */
typedef struct mc_plugin_dispatch_service {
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

    /** Bind the module’s dispatcher to a plugin instance. The returned table needs no cleanup. */
    mc_plugin_dispatch (MC_CALL* for_instance)(void* context, void* instance);
} mc_plugin_dispatch_service;

/** Initial values for the plugin dispatch service. */
#define MC_PLUGIN_DISPATCH_SERVICE_DEFAULT { sizeof(mc_plugin_dispatch_service), NULL, NULL, NULL, NULL }

/* provider and application ABI versions are separate contracts. neither is
frozen during development. plugins must not link to private core interfaces. */
#define MC_PLUGIN_ABI_VERSION MC_ABI_VERSION_ENCODE(0, 1)

/* byte limits exclude a terminating NUL. views may not contain embedded NULs. */
/** @ingroup c_plugin_types */
enum {
    MC_PLUGIN_ID_MAX_BYTES = 256, /**< Maximum length of a plugin identifier in bytes. */
    MC_PLUGIN_METADATA_MAX_BYTES = 4096, /**< Maximum length of a plugin metadata string in bytes. */
    MC_PLUGIN_DIAGNOSTIC_MAX_BYTES = 1024 * 1024 /**< Maximum length of a diagnostic message in bytes. */
};

/* a capability identifies a typed factory table. the host copies the descriptor
and ID during registration; the immutable table and anything it references stay
plugin-owned until shutdown. each table begins with its uint32_t byte size.
identifiers are limited to MC_PLUGIN_ID_MAX_BYTES. registration is
owner-thread-only during initialize and becomes visible only if initialization
succeeds. typed factory contracts use the negotiated provider ABI version. */
typedef struct mc_plugin_capability {
    /* bytes available in this descriptor; initialize with the default below. */
    uint32_t struct_size;
    /* nonempty ASCII identifier, using letters, digits, '.', '_', or '-'. */
    const char* id;
    /* immutable, suitably aligned table; null is invalid when registering. */
    const void* api;
    /* readable table bytes, matching its leading struct_size; default zero. */
    uint32_t api_size;
} mc_plugin_capability;

#define MC_PLUGIN_CAPABILITY_DEFAULT { sizeof(mc_plugin_capability), NULL, NULL, 0 }

/* provided by the core, not imported symbols. the table/context remain valid
from entry until shutdown returns. log/error functions are bootstrap-safe and
thread-safe; registration is allowed only on the initialization thread. plugins
must join their workers before returning from shutdown. all base callbacks are
required and must not throw. text and descriptor arguments are consumed during
the call; registered tables follow the capability lifetime above. log tags use
the metadata byte limit; messages use MC_PLUGIN_DIAGNOSTIC_MAX_BYTES. invalid log views are
ignored; create_error rejects them. these are not real-time APIs. */
typedef struct mc_plugin_host {
    /* readable table bytes; check before accessing a trailing field. */
    uint32_t struct_size;
    /* provider ABI supported by this host; default MC_PLUGIN_ABI_VERSION. */
    uint32_t abi_version;
    /* opaque core-owned callback state; pass unchanged to every host call. */
    void* host_context;
    /* copies/consumes text during the call; does not retain either view. */
    void (MC_CALL* log)(void* host_context, mc_log_level level, mc_string_view component, mc_string_view message);
    /* creates a core-owned error; returns MC_OK on creation, not 'code'.
    the empty output slot receives ownership; code must be a failure status. */
    mc_result (MC_CALL* create_error)(void* host_context, mc_result code, mc_string_view message, mc_error** out_error);
    /* destroys a host-created error and clears its slot; null is accepted. */
    void (MC_CALL* destroy_error)(void* host_context, mc_error** error);
    /* copies registration metadata; duplicate IDs are rejected. no factory
    becomes callable before successful initialize. there is no implicit replace.
    returns MC_ERROR_WRONG_THREAD off-owner,
    MC_ERROR_IN_FLIGHT outside initialize, or MC_ERROR_INVALID_ARGUMENT for a bad
    descriptor/duplicate ID. */
    mc_result (MC_CALL* register_plugin_capability)(void* host_context, const mc_plugin_capability* capability);
    /**
     * Dispatcher for module callbacks.
     * The host runs accepted callbacks before unloading the module,
     * including callbacks posted during initialization. Use this table for module
     * callbacks. Instance code can bind the dispatcher supplied in its services.
     */
    const mc_plugin_dispatch_service* dispatch;
} mc_plugin_host;

#define MC_PLUGIN_HOST_DEFAULT { sizeof(mc_plugin_host), MC_PLUGIN_ABI_VERSION, NULL, NULL, NULL, NULL, NULL, NULL }

/* metadata strings are UTF-8, limited to MC_PLUGIN_METADATA_MAX_BYTES (IDs use
MC_PLUGIN_ID_MAX_BYTES), and refer to immutable plugin storage through shutdown.
initialize/shutdown run on the loading thread. initialize owns all persistent
allocation; entry must leave no state needing cleanup if negotiation fails.
once initialize is entered, shutdown is called exactly once, even on failure;
shutdown must safely clean partially initialized state. plugins stay loaded
for the engine session. before shutdown/unload, the host stops plugin users,
finishes their calls/callbacks, and destroys all instances. */
typedef struct mc_plugin_api {
    /* entry receives host capacity here; return bytes actually initialized,
    never writing beyond that capacity. default sizeof(mc_plugin_api). */
    uint32_t struct_size;
    /* minimum provider ABI required; nonzero, same major, minor no newer
    than host. the default initializer uses MC_PLUGIN_ABI_VERSION. */
    uint32_t abi_version;
    /* nonempty stable ASCII plugin ID; same alphabet as capability IDs. */
    const char* id;
    /* UTF-8 display name; nonempty. default empty until entry fills it. */
    const char* name;
    /* UTF-8 version text; optional, default empty. */
    const char* version;
    /* UTF-8 author text; optional, default empty. */
    const char* author;
    /* initialize and register capabilities. out_plugin_context points to a
    null slot: assign plugin-owned state before any further fallible work.
    optional error transfers ownership to the host. required, default null. */
    mc_result (MC_CALL* initialize)(const mc_plugin_host* host, void** out_plugin_context, mc_error** out_error);
    /* called once with the state returned by initialize, including on failure.
    accept null for failed allocation; release state and join workers here.
    must not throw: the host terminates before unloading if cleanup throws. */
    void (MC_CALL* shutdown)(void* plugin_context);
} mc_plugin_api;

#define MC_PLUGIN_API_DEFAULT { sizeof(mc_plugin_api), MC_PLUGIN_ABI_VERSION, \
    NULL, NULL, NULL, NULL, NULL, NULL }

/* validate the host ABI/callbacks and the caller-provided plugin-table capacity
before mc_plugin_get_api reads host callbacks or writes plugin metadata. newer
host minor versions are accepted when they supply this SDK's required prefix/callbacks. no allocation,
host calls, or plugin-table mutation. out_error is optional, points to an empty
slot, and is cleared. after success, assign MC_PLUGIN_API_DEFAULT to out_plugin
before filling metadata/hooks; validation does not initialize the table. */
static inline mc_result mc_plugin_host_validate(
    uint32_t host_abi_version, const mc_plugin_host* host, mc_plugin_api* out_plugin, mc_error** out_error)
{
    if (out_error) {
        *out_error = NULL;
    }
    if (MC_ABI_VERSION_MAJOR(host_abi_version) != MC_ABI_VERSION_MAJOR(MC_PLUGIN_ABI_VERSION) ||
        MC_ABI_VERSION_MINOR(host_abi_version) < MC_ABI_VERSION_MINOR(MC_PLUGIN_ABI_VERSION))
    {
        return MC_ERROR_UNSUPPORTED;
    }
    if (!host || host->struct_size < sizeof(*host) || host->abi_version != host_abi_version ||
        !host->log || !host->create_error || !host->destroy_error || !host->register_plugin_capability ||
        !host->dispatch || host->dispatch->struct_size < sizeof(mc_plugin_dispatch_service) ||
        !host->dispatch->post_async || !host->dispatch->post_sync || !host->dispatch->for_instance ||
        !out_plugin || out_plugin->struct_size < sizeof(*out_plugin))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return MC_OK;
}

typedef mc_result (MC_CALL* mc_plugin_get_api_fn)(
    uint32_t host_abi_version, const mc_plugin_host* host, mc_plugin_api* out_plugin, mc_error** out_error);

/* define MC_BUILDING_PLUGIN when compiling the provider.
the only provider export. only host log/error functions may be used here.
on failure, out_error may receive a host-created error. the host validates all
required fields and ABI compatibility before invoking initialize. */
#if defined(MC_BUILDING_PLUGIN)
MC_PLUGIN_API
#endif
mc_result MC_CALL mc_plugin_get_api(
    uint32_t host_abi_version, const mc_plugin_host* host, mc_plugin_api* out_plugin, mc_error** out_error);

#ifdef __cplusplus
}
#endif
#endif
