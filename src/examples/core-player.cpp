#include <musikcore/musikcore.hpp>

#include <iostream>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: player_cpp URI [PLUGIN_DIRECTORY]\n";
        return 1;
    }

    try {
        namespace api = musik::core::api;

        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;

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

        const auto status = player.Play(argv[1]);

        if (status != MC_OK) {
            throw api::Error(status);
        }

        while (!state.done) {
            if (context.WaitAndDispatch() != MC_OK) {
                break;
            }
        }

        /* `Close()` stops this player and releases its resources. */
        const auto closed = player.Close();

        if (!state.done || state.failed || closed != MC_OK) {
            std::cerr << "Could not play the requested URI. Check the file and plugin directory.\n";
            return 1;
        }

        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
