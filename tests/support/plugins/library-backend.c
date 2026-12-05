#include <musikcore/plugin.h>
#include <musikcore/plugin/library.h>
#include <stdlib.h>
#include <string.h>

typedef struct catalog {
    int64_t track;
    char category_name[6];
    uint32_t orders;
    int delayed;
    int quiesced;
    mc_request_id pending;
    mc_library_reply_fn completion;
    void* user;
} catalog;

static mc_result MC_CALL create(void* context, mc_string_view id, mc_string_view settings, void** output) {
    (void) context;
    (void) settings;
    if (!id.length || id.data[0] == 'X') {
        return MC_ERROR_IO;
    }
    catalog* instance = calloc(1, sizeof(catalog));
    if (!instance) {
        return MC_ERROR_INTERNAL;
    }
    instance->track = 7;
    instance->orders = UINT32_C(1) << MC_TRACK_SEARCH_ALBUM;
    if (id.data[0] == 'A') {
        instance->orders |= UINT32_C(1) << MC_TRACK_SEARCH_TITLE;
    }
    *output = instance;
    return MC_OK;
}

static mc_result MC_CALL submit_operation(void* instance, mc_request_id id, const mc_library_request* request,
    mc_library_reply_fn completion, void* user) {
    catalog* library = instance;
    if (request->operation == MC_LIBRARY_OPERATION_QUERY_TRACKS) {
        const mc_track_query* query = request->payload;
        if (request->payload_size != sizeof(*query) || !query || query->struct_size != sizeof(*query) ||
            query->field_count != 1 || !query->fields || !query->limit)
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        char title[] = "Provider";
        const mc_string_view values[] = { { title, sizeof(title) - 1 }, { "Alternate", 9 } };
        const mc_library_track_values column = { values, 2 };
        const mc_library_track_row row = { library->track, &column, 1, NULL };
        const mc_library_track_page page = { query->offset ? NULL : &row, query->offset ? 0 : 1, 1 };
        mc_library_result result = MC_LIBRARY_RESULT_DEFAULT;
        result.operation = request->operation;
        result.payload = &page;
        result.payload_size = sizeof(page);
        completion(user, &result);
        memset(title, 0, sizeof(title));
        return MC_OK;
    }
    if (request->operation == MC_LIBRARY_OPERATION_LIST_CATEGORY_FIELDS) {
        if (request->payload || request->payload_size) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        memcpy(library->category_name, "genre", sizeof(library->category_name));
        const mc_string_view field = { library->category_name, sizeof(library->category_name) - 1 };
        const mc_library_category_fields fields = { &field, 1 };
        mc_library_result result = MC_LIBRARY_RESULT_DEFAULT;
        result.operation = request->operation;
        result.payload = &fields;
        result.payload_size = sizeof(fields);
        completion(user, &result);
        memset(library->category_name, 0, sizeof(library->category_name));
        return MC_OK;
    }
    if (request->operation != MC_LIBRARY_OPERATION_TRACK_SEARCH) {
        return MC_ERROR_UNSUPPORTED;
    }
    const mc_library_track_search* search = request->payload;
    if (search->options.order >= 32 || !(library->orders & (UINT32_C(1) << search->options.order))) {
        return MC_ERROR_UNSUPPORTED;
    }
    if (search->limit == 5) {
        return MC_ERROR_BUSY;
    }
    if (search->limit == 2 || search->limit == 4) {
        library->delayed = search->limit == 4;
        library->pending = id;
        library->completion = completion;
        library->user = user;
        return MC_OK;
    }
    mc_library_track_search_result rows = { &library->track, 1, NULL, NULL, 0 };
    int64_t* invalid = NULL;
    if (search->limit == 3) {
        invalid = malloc(sizeof(*invalid));
        if (!invalid) {
            return MC_ERROR_INTERNAL;
        }
        *invalid = -1;
        rows.ids = invalid;
    }
    mc_library_result result = MC_LIBRARY_RESULT_DEFAULT;
    result.operation = request->operation;
    result.payload = &rows;
    result.payload_size = sizeof(rows);
    if (search->limit == 6) result.payload_size--;
    if (search->limit == 7) result.operation = MC_LIBRARY_OPERATION_READ_THUMBNAIL;
    const uint8_t starts[] = { 0 };
    const mc_library_album_duration duration = { 0, 30 };
    if (search->limit == 8) {
        rows.album_starts = starts;
        rows.album_durations = &duration;
        rows.album_duration_count = 1;
    }
    completion(user, &result);
    free(invalid);
    return MC_OK;
}

static void MC_CALL cancel(void* instance, mc_request_id id) {
    catalog* library = instance;
    if (id && library->pending == id && !library->delayed) {
        library->pending = 0;
        mc_library_result result = MC_LIBRARY_RESULT_DEFAULT;
        result.operation = MC_LIBRARY_OPERATION_TRACK_SEARCH;
        result.status = MC_ERROR_CANCELLED;
        library->completion(library->user, &result);
    }
}

static void MC_CALL quiesce(void* instance) {
    catalog* library = instance;
    if (library->delayed && library->pending) {
        mc_library_track_search_result rows = { &library->track, 1, NULL, NULL, 0 };
        mc_library_result result = MC_LIBRARY_RESULT_DEFAULT;
        result.operation = MC_LIBRARY_OPERATION_TRACK_SEARCH;
        result.payload = &rows;
        result.payload_size = sizeof(rows);
        library->pending = 0;
        library->completion(library->user, &result);
    }
    cancel(instance, library->pending);
    library->quiesced = 1;
}

static void MC_CALL destroy(void* instance) {
    const catalog* library = instance;
    if (!library->quiesced || library->pending) {
        abort();
    }
    free(instance);
}

static mc_result MC_CALL initialize(const mc_host_api* host, void** context, mc_error** error) {
    (void) context;
    (void) error;
    static const mc_library_vtable methods = { sizeof(methods), destroy, submit_operation, cancel, quiesce };
    static const mc_library_factory factory = { sizeof(factory), NULL, &methods, create };
    mc_plugin_capability capability = MC_PLUGIN_CAPABILITY_DEFAULT;
    capability.id = (mc_string_view) { MC_PLUGIN_CAPABILITY_LIBRARY, sizeof(MC_PLUGIN_CAPABILITY_LIBRARY) - 1 };
    capability.api = &factory;
    capability.api_size = sizeof(factory);
    return host->register_plugin_capability(host->host_context, &capability);
}

static void MC_CALL shutdown_plugin(void* context) {
    (void) context;
}

MC_PLUGIN_API mc_result MC_CALL mc_plugin_get_api(uint32_t version, const mc_host_api* host, mc_plugin_api* api,
    mc_error** error) {
    (void) host;
    (void) error;
    if (version != MC_PLUGIN_ABI_VERSION) {
        return MC_ERROR_UNSUPPORTED;
    }
    *api = (mc_plugin_api) MC_PLUGIN_API_DEFAULT;
    api->id = (mc_string_view) { "test.library", sizeof("test.library") - 1 };
    api->name = api->id;
    api->initialize = initialize;
    api->shutdown = shutdown_plugin;
    return MC_OK;
}
