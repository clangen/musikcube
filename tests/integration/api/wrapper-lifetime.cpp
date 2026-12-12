#include <musikcore/player.hpp>
#include "../../support/FatalScope.h"
#include <cstring>
#include <memory>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 2) {
        return 1;
    }
    namespace api = musik::core::api;
    FatalScope scope;
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    if (std::strcmp(argv[1], "context") == 0) {
        options.services = MC_SERVICE_NONE;
        auto owner = std::make_unique<api::Context>(options);
        if (mc_context_bind_dispatcher(owner->Get()) != MC_OK) {
            return 1;
        }
        std::thread worker([&] {
            owner.reset();
        });
        worker.join();
    }
    else if (std::strcmp(argv[1], "player") == 0) {
        options.services = MC_SERVICE_PLUGINS;
        api::Context context(options);
        auto player = std::make_unique<api::Player>(context);
        const auto destroy = [](void* data, const mc_player_snapshot*) {
            static_cast<std::unique_ptr<api::Player>*>(data)->reset();
        };
        if (player->SetCallback(destroy, &player) != MC_OK || player->SetVolume(0.2) != MC_OK) {
            return 1;
        }
        context.Dispatch();
    }
    return 1;
}
