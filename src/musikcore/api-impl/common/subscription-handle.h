#pragma once

#include <musikcore/subscriptions.hpp>
#include "error.h"

/* each handle owns one connection, regardless of the arguments its callback receives. */
struct mc_subscription {
    virtual ~mc_subscription() = default;
};

template<class Connection>
struct SubscriptionHandle final : mc_subscription {
    Connection connection;
};

template<class Register>
mc_result make_subscription(mc_subscription** out, Register registerCallback) {
    if (!out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        auto handle = std::make_unique<SubscriptionHandle<decltype(registerCallback())>>();
        handle->connection = registerCallback();
        *out = handle.release();
        return MC_OK;
    });
}

/* register on the same dispatcher that will call the listener. keep each
   callback inside its own exception barrier so the next listener still runs. */
template<class Event>
mc_result register_listener(musik::core::api::Subscriptions<const Event*>& listeners,
    void (MC_CALL *callback)(void*, const Event*), void* data, mc_subscription** out)
{
    return make_subscription(out, [&] {
        return listeners.Subscribe([callback, data](const Event* event) {
            musik::core::ffi::exception_barrier(nullptr, [&] {
                callback(data, event);
                return MC_OK;
            });
        }, std::this_thread::get_id());
    });
}
