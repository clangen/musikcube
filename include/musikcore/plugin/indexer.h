#ifndef MUSIKCORE_PLUGIN_INDEXER_H
#define MUSIKCORE_PLUGIN_INDEXER_H

#include <musikcore/plugin/metadata.h>
#include <musikcore/indexer.h>
#include <musikcore/plugin/services.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MC_PLUGIN_CAPABILITY_INDEXER_SOURCE "org.musikcube.indexer_source"

/* the largest progress increment accepted by one checkpoint. */
#define MC_INDEXER_PROGRESS_MAX INT32_MAX

/* a track assembled by an indexer source before it is saved to the library. */
typedef struct mc_indexer_track_metadata mc_indexer_track_metadata;

/* completes an accepted scheduling request on the runtime owner thread. */
typedef void(MC_CALL* mc_plugin_indexer_completion_fn)(void* user_data, mc_result result);

/* indexing operations granted to a plugin for its instance lifetime. source
plugins receive only their source-bound rescan callback; general scan scheduling
is supplied separately to plugins that are allowed to control the library. */
struct mc_plugin_indexer_service {
    /* available bytes. initialize with MC_PLUGIN_INDEXER_SERVICE_DEFAULT. */
    uint32_t struct_size;

    /* host-owned scheduling state, passed unchanged to each granted callback. */
    void* context;

    /* optional source-bound rescan callback; null for general scheduling services.
    safe on source workers. requests during startup are queued; shutdown returns
    MC_ERROR_CANCELLED. this callback cannot request another source's scan. */
    mc_result (MC_CALL* request_rescan)(void* context);

    /* optional general scheduling callback. enqueue from any thread after start
    and before stop; source-only services leave this null. accepted requests
    complete once on the owner thread, including cancellation at shutdown.
    completion may run before submission returns. rejected requests have no
    callback. shares the plugin command queue with playback operations. */
    mc_result(MC_CALL* schedule_async)(
        void* context, mc_indexer_scan scan, mc_plugin_indexer_completion_fn completion, void* user_data);
};

#define MC_PLUGIN_INDEXER_SERVICE_DEFAULT { sizeof(mc_plugin_indexer_service), NULL, NULL, NULL }

/* writes tracks owned by one source during its current scan. records and
writers are valid only until the scan callback returns. i/o and internal errors
from these operations prevent later checkpoints and roll back the current batch,
even if the source returns success. call the writer and its metadata writer on the thread running the scan callback. */
typedef struct mc_indexer_writer {
    /* available bytes. initialize with MC_INDEXER_WRITER_DEFAULT. */
    uint32_t struct_size;

    /* host-owned scan state, passed unchanged to each operation. */
    void* context;

    /* create a fresh record; failure leaves the output null. */
    mc_result (MC_CALL* create_record)(void* context, mc_indexer_track_metadata** record);

    /* obtain a call-scoped writer for a record created by this scan. */
    mc_result (MC_CALL* get_writer)(void* context, mc_indexer_track_metadata* record, mc_metadata_writer* writer);

    /* release a record and clear the caller's pointer. */
    void (MC_CALL* destroy_record)(void* context, mc_indexer_track_metadata** record);

    /* save a record using a nonempty, source-specific external ID. */
    mc_result (MC_CALL* save)(void* context, const mc_indexer_track_metadata* record, mc_string_view external_id);

    /* remove this source's tracks with the specified URI. */
    mc_result (MC_CALL* remove_uri)(void* context, mc_string_view uri);

    /* remove this source's tracks with the specified external ID. */
    mc_result (MC_CALL* remove_external_id)(void* context, mc_string_view external_id);

    /* remove every track owned by this source. */
    mc_result (MC_CALL* remove_all)(void* context, uint64_t* removed);

    /* read the saved modification time, in the source's own units.
    MC_ERROR_NOT_FOUND means no matching track exists. */
    mc_result (MC_CALL* last_modified)(void* context, mc_string_view external_id, int64_t* modified);

    /* commit the current batch and report up to MC_INDEXER_PROGRESS_MAX updates.
    release the write lock until the next mutation. later rollback cannot undo
    this checkpoint, so scans must be resumable. */
    mc_result (MC_CALL* checkpoint)(void* context, uint64_t updated_tracks);
} mc_indexer_writer;

#define MC_INDEXER_WRITER_DEFAULT { sizeof(mc_indexer_writer), NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL }

/* identifies a source across scans and describes how its tracks are maintained. */
typedef struct mc_indexer_source_info {
    /* available bytes. initialize with MC_INDEXER_SOURCE_INFO_DEFAULT. */
    uint32_t struct_size;

    /* stable UTF-8 key scoped to the plugin; the host copies it. */
    mc_string_view source_key;

    /* one if external IDs survive rescans and rebuilds, otherwise zero. */
    uint32_t stable_ids;

    /* one if the host should ask the source to validate existing tracks. */
    uint32_t validate_existing_tracks;

    /* nonempty UTF-8 name shown in source selectors, at most
    MC_PLUGIN_METADATA_MAX_BYTES bytes. plugin-owned; the host copies it
    after get_info() returns. independent of source_key and plugin metadata. */
    mc_string_view display_name;

} mc_indexer_source_info;

#define MC_INDEXER_SOURCE_INFO_DEFAULT { sizeof(mc_indexer_source_info), { NULL, 0 }, 0, 0, { NULL, 0 } }

/** Choose whether to keep changes made since the last checkpoint of a successful scan. @ingroup c_plugin_types */
typedef enum mc_indexer_scan_decision MC_ENUM_BASE {
    MC_INDEXER_SCAN_ROLLBACK = 0, /**< Discard the changes since the last checkpoint. */
    MC_INDEXER_SCAN_COMMIT = 1 /**< Keep the changes since the last checkpoint. */
} mc_indexer_scan_decision;
MC_CHECK_ENUM(mc_indexer_scan_decision);

/* finds external tracks on the indexer worker. interrupt may run concurrently;
all other calls on one instance are serialized. */
typedef struct mc_indexer_source_vtable {
    /* available bytes. initialize with MC_INDEXER_SOURCE_VTABLE_DEFAULT. */
    uint32_t struct_size;

    /* destroy after scanning and interruption have both finished. */
    void (MC_CALL* destroy)(void* instance);

    /* describe the source; returned text remains valid until destroy. */
    mc_result (MC_CALL* get_info)(void* instance, mc_indexer_source_info* info);

    /* prepare for a scan before the host makes the instance interruptible. */
    mc_result (MC_CALL* begin_scan)(void* instance, mc_error** error);

    /* scan UTF-8 paths. paths and writer expire when this call returns. */
    mc_result (MC_CALL* scan)(void* instance, const mc_string_view* paths, size_t path_count,
        const mc_indexer_writer* writer, mc_indexer_scan_decision* decision, mc_error** error);

    /* inspect an existing track and remove it through writer when stale.
    last_modified is the track's stored filetime, in the source's own units. */
    mc_result (MC_CALL* validate_track)(void* instance, mc_string_view external_id,
        int64_t last_modified, const mc_indexer_writer* writer, mc_error** error);

    /* finish after begin_scan, including on cancellation or failure. */
    mc_result (MC_CALL* end_scan)(void* instance, mc_indexer_scan_decision decision, mc_error** error);

    /* request that an active scan return promptly; safe from another thread. */
    void (MC_CALL* interrupt)(void* instance);
} mc_indexer_source_vtable;

#define MC_INDEXER_SOURCE_VTABLE_DEFAULT { sizeof(mc_indexer_source_vtable), NULL, NULL, NULL, NULL, NULL, NULL, NULL }

/* creates independent indexer sources that remain valid until plugin shutdown. */
typedef struct mc_indexer_source_factory {
    /* available bytes. initialize with MC_INDEXER_SOURCE_FACTORY_DEFAULT. */
    uint32_t struct_size;

    /* plugin-owned factory state, passed unchanged to create. */
    void* context;

    /* immutable instance operations, valid until plugin shutdown. */
    const mc_indexer_source_vtable* instance_api;

    /* write the new source to instance; on failure set it to null. */
    mc_result (MC_CALL* create)(void* context, const mc_plugin_services* services,
        void** instance, mc_error** error);
} mc_indexer_source_factory;

#define MC_INDEXER_SOURCE_FACTORY_DEFAULT { sizeof(mc_indexer_source_factory), NULL, NULL, NULL }

#ifdef __cplusplus
}
#endif
#endif
