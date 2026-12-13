#include <musikcore/musikcore.h>

#include <chrono>
#include <cstdio>
#include "../host-wakeup.h"
#include <memory>

int main(int argc, char** argv) {
    if (argc != 3) {
        return 1;
    }
    const std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)> wake(
        test_host_event_create(), test_host_event_destroy);
    if (!wake) {
        return 1;
    }
    mc_player_state state = MC_PLAYER_STOPPED;
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.plugin_directory = argv[1];
    options.wakeup = test_host_event_signal;
    options.wakeup_user_data = wake.get();
    options.services = MC_SERVICE_PLUGINS;
    mc_context* context = nullptr;
    mc_player* player = nullptr;
    mc_subscription* listener = nullptr;
    if (mc_context_create(&options, &context, nullptr) != MC_OK ||
        mc_player_create(context, &player) != MC_OK ||
        mc_player_register_listener(player, [](void* data, const mc_player_event* notification) {
            *static_cast<mc_player_state*>(data) = notification->payload.snapshot.state;
        }, &state, &listener) != MC_OK ||
        mc_player_play_uri(player, argv[2]) != MC_OK)
    {
        std::fputs("installed decoder consumer could not start playback\n", stderr);
        return 1;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (mc_context_dispatch(context) == MC_OK && state != MC_PLAYER_FAILED) {
        if (state == MC_PLAYER_FINISHED) {
            mc_unregister_listener(&listener);
            mc_player_destroy(&player);
            return mc_context_destroy(&context) == MC_OK ? 0 : 1;
        }
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (remaining <= 0 || !test_host_event_wait_for(wake.get(), static_cast<unsigned>(remaining))) {
            break;
        }
    }
    mc_unregister_listener(&listener);
    std::fprintf(stderr, "installed decoder playback failed or timed out (state %u)\n", state);
    mc_player_destroy(&player);
    mc_context_destroy(&context);
    return 1;
}
