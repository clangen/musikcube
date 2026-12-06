#pragma once

#include <musikcore/context.h>
#include <chrono>
#include <future>

/* the host keeps dispatching while a worker uses a synchronous service API. */
template<class Operation>
auto CallFromTestWorker(mc_context* context, Operation operation) {
    auto worker = std::async(std::launch::async, std::move(operation));
    while (worker.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
        mc_context_dispatch(context);
    }
    return worker.get();
}
