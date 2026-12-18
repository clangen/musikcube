#ifndef MUSIKCORE_PLUGIN_SERVICES_H
#define MUSIKCORE_PLUGIN_SERVICES_H

#include <musikcore/plugin.h>
#include <musikcore/plugin/audio.h>
#include <musikcore/plugin/settings.h>

typedef struct mc_plugin_media_service mc_plugin_media_service;
typedef struct mc_plugin_indexer_service mc_plugin_indexer_service;
typedef struct mc_plugin_playback_service mc_plugin_playback_service;
typedef struct mc_plugin_library_service mc_plugin_library_service;

/* host-owned services available to a plugin instance through destroy. a
decoder receives audio_scratch so it can write directly into the host's buffer. */
struct mc_plugin_services {
    /* available bytes. initialize with MC_PLUGIN_SERVICES_DEFAULT. */
    uint32_t struct_size;

    /* optional host cancellation latch. its callbacks can run on plugin workers. */
    const mc_cancel_token* cancel;

    /* required when creating a decoder. other plugin families may receive null. */
    const mc_plugin_audio_scratch_service* audio_scratch;

    /* shared stream and decoder factories. valid for the instance lifetime. */
    const mc_plugin_media_service* media;

    /* NUL-terminated UTF-8 application data directory, owned by the host until the instance is destroyed.
       NULL or an empty string means unavailable. */
    const char* data_directory;

    /* saved settings for this plugin. required for output and indexer
    source instances and valid for the instance lifetime. */
    const mc_plugin_settings_service* settings;

    /* granted indexing operations. sources receive source-bound rescans;
    playback remotes may receive general scan scheduling. */
    const mc_plugin_indexer_service* indexer;

    /* The same host supplied to the module at initialization. A callback posted
       through host->dispatch may run after this instance is destroyed. */
    const mc_plugin_host* host;

    /* granted playback operations; valid until the plugin instance is destroyed. */
    const mc_plugin_playback_service* playback;

    /* local library operations; valid until the plugin instance is destroyed. */
    const mc_plugin_library_service* library;

    /* required for every plugin instance. bind it once with
       mc_plugin_dispatch_for_instance() to post callbacks to the main thread. */
    const mc_plugin_dispatch_service* instance_dispatch;
};

#define MC_PLUGIN_SERVICES_DEFAULT { sizeof(mc_plugin_services), NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL }

/* bind during create. after create succeeds, use post_async or post_sync
directly and check its result. keep the instance and any data used by a
callback alive until the callback returns. */
static inline mc_plugin_dispatch mc_plugin_dispatch_for_instance(const mc_plugin_services* services, void* instance) {
    if (instance && services && services->struct_size >= sizeof(mc_plugin_services)) {
        const mc_plugin_dispatch_service* dispatcher = services->instance_dispatch;
        if (dispatcher && dispatcher->struct_size >= sizeof(mc_plugin_dispatch_service) && dispatcher->for_instance) {
            return dispatcher->for_instance(dispatcher->context, instance);
        }
    }
    const mc_plugin_dispatch empty = MC_PLUGIN_DISPATCH_DEFAULT;
    return empty;
}

#endif
