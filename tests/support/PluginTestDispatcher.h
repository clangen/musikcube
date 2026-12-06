#pragma once

#include <musikcore/runtime/Dispatcher.h>
#include <cstdlib>

inline musik::core::runtime::Dispatcher& pluginTestDispatcher() {
    thread_local musik::core::runtime::Dispatcher dispatcher("plugin test main");
    if (dispatcher.Bind() != MC_OK) {
        std::abort();
    }
    return dispatcher;
}
