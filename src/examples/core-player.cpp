#include "wakeup.h"

#include <musikcore/musikcore.hpp>
#include <iostream>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: core-player <URI> [plugin-directory]\n";
        return 1;
    }

    try {
        namespace api = musik::core::api;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        options.wakeup = wake_main_thread;
        if (argc == 3) {
            options.plugin_directory = argv[2];
        }

        /* the callback may run until the player closes. keep its state alive until then. */
        struct PlaybackState {
            bool done = false;
            bool failed = false;
        } state;

        api::Context context(options);
        api::Player player(context);

        auto changed = [&state](const mc_player_event& notification) {
            if (notification.type != MC_PLAYER_STATE_CHANGED) {
                return;
            }

            const auto current = notification.payload.snapshot.state;
            state.failed = current == MC_PLAYER_FAILED;
            state.done = state.failed || current == MC_PLAYER_FINISHED;
        };

        auto listener = player.RegisterListener(changed);

        if (player.Play(argv[1]) != MC_OK) {
            return 1;
        }

        while (!state.done) {
            wait_for_work();
            if (context.Dispatch() != MC_OK) {
                break;
            }
        }
        /* `Close()` stops this player and releases its resources. */
        const auto closed = player.Close();
        return state.done && !state.failed && closed == MC_OK ? 0 : 1;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
