#include "../../support/plugins/TestHostDispatch.h"
#include <musikcore/plugin.h>
#include <musikcore/plugin/library.h>
#include <musikcore/plugin/media.h>
#include <musikcore/plugin/audio.h>
#include <musikcore/plugin/visualizer.h>
#include <musikcore/plugin/output.h>
#include <musikcore/plugin/indexer.h>
#include <musikcore/plugin/playback-remote.h>
#include <musikcore/plugin/tag.h>

#include <stdio.h>
#include <stdlib.h>

/* defaults are safe empty descriptions, not already callable objects. check
their byte prefixes because hosts use them to validate cross-library layouts. */
static void require(int condition, const char* message) {
    if (!condition) {
        fprintf(stderr, "plugin header defaults: %s\n", message);
        abort();
    }
}

/* bootstrap callbacks are present but never invoked by entry validation. */
static unsigned bootstrap_calls = 0;

/* count accidental logging during a validation-only helper. */
static void MC_CALL log_message(void* context, mc_log_level level, mc_string_view tag, mc_string_view text) {
    (void) context;
    (void) level;
    (void) tag;
    (void) text;
    ++bootstrap_calls;
}

/* entry validation must not allocate error objects through host callbacks. */
static mc_result MC_CALL create_error(void* context, mc_result code, mc_string_view text, mc_error** error) {
    (void) context;
    (void) code;
    (void) text;
    (void) error;
    ++bootstrap_calls;
    return MC_ERROR_INTERNAL;
}

/* entry validation must not destroy resources through host callbacks. */
static void MC_CALL destroy_error(void* context, mc_error** error) {
    (void) context;
    (void) error;
    ++bootstrap_calls;
}

/* registration belongs to initialize, never entry validation. */
static mc_result MC_CALL register_plugin_capability(void* context, const mc_plugin_capability* capability) {
    (void) context;
    (void) capability;
    ++bootstrap_calls;
    return MC_OK;
}

/* one shared helper owns version/prefix checks. reject malformed inputs without
mutating the plugin table, accept future host minors, and preserve output tails. */
static void checkEntryValidation(void) {
    mc_plugin_host host = MC_PLUGIN_HOST_DEFAULT;
    host.dispatch = &testHostDispatch;
    host.log = log_message;
    host.create_error = create_error;
    host.destroy_error = destroy_error;
    host.register_plugin_capability = register_plugin_capability;
    mc_plugin_api plugin = MC_PLUGIN_API_DEFAULT;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_OK,
        "valid host passes entry validation");
    require(plugin.struct_size == sizeof(plugin) && plugin.abi_version == MC_PLUGIN_ABI_VERSION && !plugin.initialize,
        "entry validation preserves the caller table");

    /* compatibility uses major/minor independently of application ABI versions. */
    const uint16_t major = MC_ABI_VERSION_MAJOR(MC_PLUGIN_ABI_VERSION);
    const uint16_t minor = MC_ABI_VERSION_MINOR(MC_PLUGIN_ABI_VERSION);
    host.abi_version = MC_ABI_VERSION_ENCODE(major + 1, 0);
    require(mc_plugin_host_validate(host.abi_version, &host, &plugin, NULL) == MC_ERROR_UNSUPPORTED,
        "different plugin ABI major is rejected");
    require(mc_plugin_host_validate(0, &host, &plugin, NULL) == MC_ERROR_UNSUPPORTED, "missing plugin ABI is rejected");
    if (minor > 0) {
        host.abi_version = MC_ABI_VERSION_ENCODE(major, minor - 1);
        require(mc_plugin_host_validate(host.abi_version, &host, &plugin, NULL) == MC_ERROR_UNSUPPORTED,
            "older host minor is rejected");
    }
    host.abi_version = MC_ABI_VERSION_ENCODE(major, minor + 1);
    require(mc_plugin_host_validate(host.abi_version, &host, &plugin, NULL) == MC_OK,
        "newer compatible host minor is accepted");
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "host argument and table must agree on the negotiated version");
    host.abi_version = MC_PLUGIN_ABI_VERSION;

    /* invalid prefixes and missing callbacks fail before touching output fields. */
    const char sentinel[] = "untouched";
    plugin.name = sentinel;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, NULL, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT &&
            plugin.name == sentinel,
        "null host leaves output unchanged");
    host.struct_size = sizeof(uint32_t);
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "truncated host is rejected");
    host.struct_size = offsetof(mc_plugin_host, dispatch);
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "host table must include dispatch");
    host.struct_size = sizeof(host);
    host.dispatch = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing dispatcher is rejected");
    mc_plugin_dispatch_service dispatch = testHostDispatch;
    host.dispatch = &dispatch;
    dispatch.struct_size = offsetof(mc_plugin_dispatch_service, for_instance);
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "truncated dispatch table is rejected");
    dispatch = testHostDispatch;
    dispatch.post_async = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing asynchronous post is rejected");
    dispatch = testHostDispatch;
    dispatch.post_sync = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing synchronous post is rejected");
    dispatch = testHostDispatch;
    dispatch.for_instance = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing instance binding is rejected");
    host.dispatch = &testHostDispatch;
    host.log = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing log callback is rejected");
    host.log = log_message;
    host.create_error = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing error allocator is rejected");
    host.create_error = create_error;
    host.destroy_error = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing error destructor is rejected");
    host.destroy_error = destroy_error;
    host.register_plugin_capability = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "missing registrar is rejected");
    host.register_plugin_capability = register_plugin_capability;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, NULL, NULL) == MC_ERROR_INVALID_ARGUMENT,
        "null output table is rejected");
    plugin.struct_size = sizeof(uint32_t);
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &plugin, NULL) == MC_ERROR_INVALID_ARGUMENT &&
            plugin.name == sentinel,
        "truncated output table is unchanged");

    /* a newer caller's tail is not part of this SDK's writable prefix. */
    struct ExtendedPlugin {
        mc_plugin_api api;
        uint64_t tail;
    } extended = { MC_PLUGIN_API_DEFAULT, 1234 };
    extended.api.struct_size = sizeof(extended);
    mc_error* error = NULL;
    require(mc_plugin_host_validate(MC_PLUGIN_ABI_VERSION, &host, &extended.api, &error) == MC_OK && !error &&
            extended.tail == 1234 && extended.api.struct_size == sizeof(extended),
        "entry validation preserves the caller prefix and future storage");
    require(bootstrap_calls == 0, "entry validation calls no host services");
}

/* compile and inspect each new initializer from a strict C11 translation unit. */
int main(void) {
    checkEntryValidation();
    mc_plugin_host host = MC_PLUGIN_HOST_DEFAULT;
    mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
    mc_plugin_dispatch_service legacy = MC_PLUGIN_DISPATCH_SERVICE_DEFAULT;
    legacy.struct_size = offsetof(mc_plugin_dispatch_service, for_instance);
    host.dispatch = &legacy;
    services.host = &host;
    services.instance_dispatch = &legacy;
    int instance = 0;
    const mc_plugin_dispatch binding = mc_plugin_dispatch_for_instance(&services, &instance);
    require(!binding.post_async && !binding.post_sync, "older dispatch tables have no instance binding");
    const mc_cancel_token cancel = MC_CANCEL_TOKEN_DEFAULT;
    const mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
    const mc_media_hint hint = MC_MEDIA_HINT_DEFAULT;
    const mc_plugin_audio_scratch_service audio = MC_PLUGIN_AUDIO_SCRATCH_SERVICE_DEFAULT;
    const mc_output output = MC_OUTPUT_DEFAULT;
    const mc_output_callbacks callbacks = MC_OUTPUT_CALLBACKS_DEFAULT;
    const mc_output_options options = MC_OUTPUT_OPTIONS_DEFAULT;
    const mc_output_buffer buffer = MC_OUTPUT_BUFFER_DEFAULT;
    const mc_output_timing timing = MC_OUTPUT_TIMING_DEFAULT;
    const mc_output_vtable methods = MC_OUTPUT_VTABLE_DEFAULT;
    const mc_output_factory factory = MC_OUTPUT_FACTORY_DEFAULT;
    const mc_plugin_visualizer_vtable visualizer = MC_PLUGIN_VISUALIZER_VTABLE_DEFAULT;
    const mc_visualizer_factory visualizer_factory = MC_VISUALIZER_FACTORY_DEFAULT;
    const mc_indexer_writer writer = MC_INDEXER_WRITER_DEFAULT;
    const mc_indexer_source_info source = MC_INDEXER_SOURCE_INFO_DEFAULT;
    const mc_plugin_indexer_service source_host = MC_PLUGIN_INDEXER_SERVICE_DEFAULT;
    const mc_plugin_playback_service playback_service = MC_PLUGIN_PLAYBACK_SERVICE_DEFAULT;
    const mc_plugin_library_service library_service = MC_PLUGIN_LIBRARY_SERVICE_DEFAULT;
    const mc_plugin_settings_service settings_service = MC_PLUGIN_SETTINGS_SERVICE_DEFAULT;
    const mc_plugin_media_service media_service = MC_PLUGIN_MEDIA_SERVICE_DEFAULT;
    const mc_indexer_source_vtable source_methods = MC_INDEXER_SOURCE_VTABLE_DEFAULT;
    const mc_indexer_source_factory source_factory = MC_INDEXER_SOURCE_FACTORY_DEFAULT;
    const mc_tag_reader_factory tag_factory = MC_TAG_READER_FACTORY_DEFAULT;
    const mc_playback_remote_factory remote = MC_PLAYBACK_REMOTE_FACTORY_DEFAULT;
    const mc_playback_remote_vtable remote_methods = MC_PLAYBACK_REMOTE_VTABLE_DEFAULT;
    const mc_plugin_playback_event remote_event = MC_PLUGIN_PLAYBACK_EVENT_DEFAULT;
    const mc_plugin_library_event library_event = MC_PLUGIN_LIBRARY_EVENT_DEFAULT;

    /* unset cancellation and PCM expose no implicit resource lifetime. */
    require(cancel.struct_size == sizeof(cancel) && !cancel.context && !cancel.is_cancelled, "cancel");
    require(!pcm.data && !pcm.frame_count && !pcm.format.sample_rate, "PCM");
    require(hint.struct_size == sizeof(hint) && !hint.uri.length && !hint.extension.length, "media hint");
    require(
        audio.struct_size == sizeof(audio) && !audio.create && !audio.begin_write && !audio.end_write, "audio host");

    /* defaults do not accidentally claim a live instance, token, or device clock. */
    require(!output.instance && !output.api, "output");
    require(callbacks.struct_size == sizeof(callbacks) && !callbacks.completed && !callbacks.ready, "callbacks");
    require(options.struct_size == sizeof(options) && options.initial_volume == 1 && !options.queue_capacity_frames,
        "output options");
    require(!buffer.token && !buffer.pcm.data, "buffer");
    require(!timing.valid_flags && !timing.generation, "timing");
    require(methods.struct_size == sizeof(methods) && !methods.destroy && !methods.queue_audio_buffer && !methods.stop,
        "vtable");
    require(factory.struct_size == sizeof(factory) && !factory.instance_api && !factory.create, "factory");
    require(visualizer.struct_size == sizeof(visualizer) && !visualizer.write_pcm && !visualizer.write_spectrum,
        "visualizer vtable");
    require(visualizer_factory.struct_size == sizeof(visualizer_factory) && !visualizer_factory.inputs &&
        !visualizer_factory.create, "visualizer factory");
    /* an empty source cannot accidentally write, rescan, or claim an identity. */
    require(writer.struct_size == sizeof(writer) && !writer.create_record && !writer.save, "indexer writer");
    require(source.struct_size == sizeof(source) && !source.source_key && !source.stable_ids &&
            !source.display_name,
        "indexer source");
    require(
        source_host.struct_size == sizeof(source_host) && !source_host.request_rescan && !source_host.schedule_async,
        "indexer source host");
    require(playback_service.struct_size == sizeof(playback_service) && !playback_service.read_state &&
            !playback_service.control_async && !playback_service.set_volume_async && !playback_service.with_playback_async &&
            !playback_service.get_equalizer_state && !playback_service.set_equalizer_enabled &&
            !playback_service.set_equalizer_gains && !playback_service.read_output_configuration &&
            !playback_service.read_output_driver_configuration && !playback_service.configure_output &&
            !playback_service.reload_output,
        "playback service");
    require(library_service.struct_size == sizeof(library_service) && !library_service.search_tracks &&
            !library_service.read_tracks_async && !library_service.run_query,
        "library service");
    require(settings_service.struct_size == sizeof(settings_service) && !settings_service.context &&
            !settings_service.write_values,
        "settings service");
    require(media_service.struct_size == sizeof(media_service) && !media_service.create_stream &&
            !media_service.create_decoder,
        "media service");
    require(source_methods.struct_size == sizeof(source_methods) && !source_methods.scan && !source_methods.interrupt,
        "indexer source operations");
    require(source_factory.struct_size == sizeof(source_factory) && !source_factory.create, "indexer source factory");
    require(tag_factory.struct_size == sizeof(tag_factory) && !tag_factory.create, "tag reader factory");
    /* an empty remote cannot start a worker or claim runtime services. */
    require(remote.struct_size == sizeof(remote) && !remote.create, "remote factory");
    require(remote_methods.struct_size == sizeof(remote_methods) && !remote_methods.start &&
        !remote_methods.request_stop && !remote_methods.join && !remote_methods.library_changed, "remote lifecycle");
    require(library_event.struct_size == sizeof(library_event) && !library_event.payload.playlist,
        "empty library notification");
    require(!remote_event.payload.track,
        "remote event");
    return 0;
}
