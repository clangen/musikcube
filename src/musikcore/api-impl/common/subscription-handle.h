#pragma once

#include <musikcore/subscriptions.hpp>
#include <variant>

/* the public token disconnects either an event carrying data or a change notification. */
struct mc_subscription {
    std::variant<musik::core::api::Subscriptions<const void*>::Connection,
        musik::core::api::Subscriptions<>::Connection>
        connection;
};
