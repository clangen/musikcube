#include "wakeup.h"

#include <musikcore/musikcore.h>
#include <stdio.h>

struct query_state {
    bool done;
    mc_result status;
};

/* the callback owns the page. print its titles before releasing it. */
static void MC_CALL completed(mc_result status, mc_track_page* page, const mc_error* error, void* data) {
    struct query_state* state = data;
    state->done = true;
    state->status = status;
    if (error) {
        const mc_string_view message = mc_error_get_message(error);
        fwrite(message.data, 1, message.length, stderr);
    }
    for (size_t row = 0; row < mc_track_page_get_count(page); ++row) {
        const mc_string_view title = mc_track_page_get_string(page, row, 0);
        fwrite(title.data, 1, title.length, stdout);
        fputc('\n', stdout);
    }
    mc_track_page_destroy(&page);
}

int main(int argc, char** argv) {
    if (argc != 2) {
        return 1;
    }
    mc_context* context = NULL;
    mc_library* library = NULL;
    mc_playback* playback = NULL;
    struct query_state state = { false, MC_ERROR_INTERNAL };

    /* the default context starts all services. choose MC_SERVICE_PLAYBACK to start
    playback and its dependencies without starting the indexer. */
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.wakeup = wake_main_thread;
    options.plugin_directory = argv[1];
    options.flags = MC_CONTEXT_START_LOCAL;
    mc_track_query query = MC_TRACK_QUERY_DEFAULT;
    mc_request_id request = 0;
    if (mc_context_create(&options, &context, NULL) == MC_OK &&
        mc_context_get_library(context, &library) == MC_OK &&
        mc_context_get_playback(context, &playback) == MC_OK &&
        mc_library_query_tracks_async(context, library, &query, completed, &state, &request) == MC_OK) {

        while (!state.done) {
            wait_for_work();
            if (mc_context_dispatch(context) != MC_OK) {
                break;
            }
        }
    }

    /* a pending query can still call its completion during shutdown. */
    const mc_result stopped = mc_context_destroy(&context);
    mc_playback_destroy(&playback);
    mc_library_destroy(&library);
    return state.done && state.status == MC_OK && stopped == MC_OK ? 0 : 1;
}
