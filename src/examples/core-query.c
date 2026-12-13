#include "wakeup.h"

#include <musikcore/musikcore.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

struct query_state {
    bool done;
    mc_result result;
};

static void MC_CALL completed(mc_result result, mc_track_page* page, const mc_error* error, void* data) {
    struct query_state* state = data;
    state->done = true;
    state->result = result;
    if (error) {
        const mc_string_view message = mc_error_get_message(error);
        fwrite(message.data, 1, message.length, stderr);
        fputc('\n', stderr);
    }
    for (size_t row = 0; result == MC_OK && row < mc_track_page_get_count(page); ++row) {
        const mc_string_view title = mc_track_page_get_string(page, row, 0);
        fwrite(title.data, 1, title.length, stdout);
        fputc('\n', stdout);
    }
    mc_track_page_destroy(&page);
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        fputs("Usage: query LIBRARY_DIRECTORY [SOURCE_ID|none]\n", stderr);
        return 1;
    }

    /* with no source argument, the query includes tracks from every source. */
    int32_t source_id = 0;
    mc_library_source_filter sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
    mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
    if (argc == 3) {
        scope.sources = &sources;
        if (strcmp(argv[2], "none") != 0) {
            char* end = NULL;
            errno = 0;
            const long id = strtol(argv[2], &end, 10);
            if (errno || end == argv[2] || *end || id < 0 || id > INT32_MAX) {
                return 1;
            }
            source_id = (int32_t) id;
            sources.ids = &source_id;
            sources.count = 1;
        }
    }

    mc_context* context = NULL;
    mc_library* library = NULL;
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    /* read the existing library without starting playback or indexing. */
    options.services = MC_SERVICE_NONE;
    options.wakeup = wake_main_thread;

    mc_library_options library_options = MC_LIBRARY_OPTIONS_DEFAULT;
    library_options.locator = argv[1];
    mc_track_query query = MC_TRACK_QUERY_DEFAULT;
    mc_request_id request = 0;
    struct query_state state = { 0, MC_ERROR_INTERNAL };
    mc_result status = mc_context_create(&options, &context, NULL);
    if (status != MC_OK) {
        goto cleanup;
    }

    status = mc_library_create(&library_options, &library);
    if (status != MC_OK) {
        goto cleanup;
    }

    status = mc_library_set_scope(library, &scope);
    if (status != MC_OK) {
        goto cleanup;
    }

    status = mc_library_query_tracks_async(context, library, &query, completed, &state, &request);
    if (status != MC_OK) {
        goto cleanup;
    }

    /* the worker wakes this thread when it can print the results. */
    while (!state.done) {
        wait_for_work();
        status = mc_context_dispatch(context);
        if (status != MC_OK) {
            goto cleanup;
        }
    }
    status = state.result;

cleanup:
    mc_context_destroy(&context);
    mc_library_destroy(&library);
    if (status != MC_OK) {
        fprintf(stderr, "Library query failed (error %d).\n", (int)status);
    }
    return status == MC_OK ? 0 : 1;
}
