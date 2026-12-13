#include "wakeup.h"

#include <musikcore/musikcore.h>
#include <stdio.h>
#include <string.h>

struct search_result {
    bool done;
    mc_result status;
    mc_track_list* tracks;
};

static void MC_CALL tracks_found(mc_result status, mc_track_list* tracks, const mc_error* error, void* data) {
    struct search_result* search = data;
    search->status = status;
    search->tracks = tracks; /* the callback takes ownership of this list. */
    search->done = true;
    if (error) {
        mc_string_view message = mc_error_get_message(error);
        fwrite(message.data, 1, message.length, stderr);
        fputc('\n', stderr);
    }
}

static void MC_CALL playback_changed(void* data, const mc_playback_event* event) {
    (void)event;
    bool* changed = data;
    *changed = true;
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fputs("Usage: core-queue PLUGIN_DIRECTORY SEARCH_TEXT\n", stderr);
        return 1;
    }

    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_PLAYBACK;
    options.wakeup = wake_main_thread;
    options.flags = MC_CONTEXT_START_LOCAL;
    options.plugin_directory = argv[1];

    mc_context* context = NULL;
    mc_subscription* listener = NULL;
    mc_playback* playback = NULL;
    struct search_result matches = { false, MC_ERROR_INTERNAL, NULL };

    mc_track_search search = MC_TRACK_SEARCH_DEFAULT;
    search.filter.track_filter.data = argv[2];
    search.filter.track_filter.length = strlen(argv[2]);
    mc_request_id request = 0;
    mc_result status = mc_context_create(&options, &context, NULL);
    if (status != MC_OK) {
        goto cleanup;
    }

    /* NULL selects the library configured on this context. */
    status = mc_library_open_track_search_async(context, NULL, &search, tracks_found, &matches, &request);
    if (status != MC_OK) {
        goto cleanup;
    }

    /* `mc_context_dispatch()` runs `tracks_found()` on this thread when the search finishes. */
    while (!matches.done) {
        wait_for_work();
        status = mc_context_dispatch(context);
        if (status != MC_OK) {
            goto cleanup;
        }
    }

    status = matches.status;
    if (status != MC_OK) {
        goto cleanup;
    }
    size_t count = mc_track_list_get_count(matches.tracks);
    if (!count) {
        puts("No matching tracks.");
        goto cleanup;
    }

    /* playing a search result replaces the queue. index zero starts its first song. */
    status = mc_context_get_playback(context, &playback);
    if (status != MC_OK) {
        goto cleanup;
    }
    bool changed = false;
    const mc_playback_event_type events[] = { MC_PLAYBACK_CHANGED_STATE, MC_PLAYBACK_CHANGED_STREAM };
    status = mc_playback_register_listener(playback, playback_changed, &changed, events, 2, &listener);
    if (status != MC_OK) {
        goto cleanup;
    }

    status = mc_playback_play_result(playback, matches.tracks, 0);
    if (status != MC_OK) {
        goto cleanup;
    }
    printf("Tracks queued: %zu\n", count);

    /* a playback notification tells us when to read the new state. */
    for (;;) {
        wait_for_work();
        status = mc_context_dispatch(context);
        if (status != MC_OK) {
            goto cleanup;
        }
        if (!changed) {
            continue;
        }

        changed = false;
        mc_playback_state state = MC_PLAYBACK_STATE_DEFAULT;
        status = mc_playback_get_state(playback, &state);
        if (status != MC_OK) {
            goto cleanup;
        }
        if (state.stream == MC_PLAYBACK_STREAM_OPEN_FAILED) {
            fputs("Could not open the track.\n", stderr);
            status = MC_ERROR_IO;
            goto cleanup;
        }
        if (state.transport_state == MC_PLAYBACK_STOPPED) {
            break;
        }
    }

cleanup:
    mc_unregister_listener(&listener);
    mc_playback_destroy(&playback);
    if (context && mc_context_destroy(&context) != MC_OK) {
        return 1;
    }
    mc_track_list_destroy(&matches.tracks);
    if (status != MC_OK) {
        fprintf(stderr, "musikcore error %d\n", (int)status);
    }
    return status == MC_OK ? 0 : 1;
}
