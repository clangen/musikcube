#pragma once

#include <musikcore/audio/UriPlayer.h>

struct mc_player {
    std::shared_ptr<musik::core::audio::UriPlayer> session;
};
