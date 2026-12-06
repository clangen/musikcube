#pragma once

#include <musikcore/api-impl/sdk/uri-player.h>

namespace musik::core::runtime { class Dispatcher; }

struct mc_player {
    std::weak_ptr<musik::core::runtime::Dispatcher> mainDispatcher;
    std::shared_ptr<musik::core::ffi::UriPlayer> session;
};
