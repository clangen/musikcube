#include <musikcore/musikcore.h>

#include <stdio.h>

struct playback_state {
    bool done;
    bool failed;
};

/* remember the final state here. the main loop closes the player after dispatch returns. */
static void MC_CALL changed(void* data, const mc_player_event* event) {
    if (event->type != MC_PLAYER_STATE_CHANGED) {
        return;
    }

    const mc_player_snapshot* snapshot = &event->payload.snapshot;
    struct playback_state* state = data;

    state->failed = snapshot->state == MC_PLAYER_FAILED;
    state->done = state->failed || snapshot->state == MC_PLAYER_FINISHED;
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        fputs("Usage: player_c URI [PLUGIN_DIRECTORY]\n", stderr);
        return 1;
    }

    mc_context* context = NULL;
    mc_subscription* listener = NULL;
    mc_player* player = NULL;
    struct playback_state state = { false, false };

    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    /* playing a file needs the decoder and output plugins. */
    options.services = MC_SERVICE_PLUGINS;

    if (argc == 3) {
        options.plugin_directory = argv[2];
    }

    if (mc_context_create(&options, &context, NULL) == MC_OK &&
        mc_player_create(context, &player) == MC_OK &&
        mc_player_register_listener(player, changed, &state, &listener) == MC_OK &&
        mc_player_play_uri(player, argv[1]) == MC_OK)
    {
        while (!state.done) {
            if (mc_context_wait_and_dispatch(context) != MC_OK) {
                break;
            }
        }
    }

    /* keep the callback state alive until the player and context have closed. */
    const bool passed = state.done && !state.failed;

    if (!passed) {
        fputs("Could not play the requested URI. Check the file and plugin directory.\n", stderr);
    }

    mc_unregister_listener(&listener);
    const mc_result closed = mc_player_destroy(&player);
    const mc_result stopped = mc_context_destroy(&context);

    return passed && closed == MC_OK && stopped == MC_OK ? 0 : 1;
}
