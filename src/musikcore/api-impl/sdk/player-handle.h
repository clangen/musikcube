#pragma once

#include <musikcore/api-impl/sdk/uri-player.h>

struct mc_player {
    std::shared_ptr<musik::core::ffi::UriPlayer> session;
};
