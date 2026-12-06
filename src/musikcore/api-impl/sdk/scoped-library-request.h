#pragma once

#include <musikcore/library/LibraryScopeState.h>
#include <musikcore/library.h>
#include "context-internal.h"

/* keeps cancellation connected until delivery. callbacks acquire shared ownership
before touching request state, including during reentrant disconnect. */
class ScopedLibraryRequest {
    using Scope = musik::core::library::LibraryScopeState;

public:
    static std::shared_ptr<ScopedLibraryRequest> Create(
        mc_context* context, std::shared_ptr<Scope> state) {
        auto snapshot = state->Capture();
        auto request =
            std::shared_ptr<ScopedLibraryRequest>(new ScopedLibraryRequest(context->mainDispatcher, std::move(state), std::move(snapshot)));
        request->subscription =
            request->state->SubscribeRequests([weak = std::weak_ptr<ScopedLibraryRequest>(request)] {
                if (const auto self = weak.lock()) {
                    self->Changed();
                }
            });
        return request;
    }

    bool IsCurrent() const {
        return this->state->IsCurrent(this->snapshot);
    }

    const Scope::Value& Sources() const { return *this->snapshot; }

    void Bind(mc_request_id request) {
        this->request = request;
        /* a scope change may have happened while the dispatcher was reserving the ID. */
        this->Changed();
    }

private:
    ScopedLibraryRequest(std::weak_ptr<musik::core::runtime::Dispatcher> mainDispatcher,
        std::shared_ptr<Scope> state, std::shared_ptr<const Scope::Value> snapshot)
    : mainDispatcher(std::move(mainDispatcher))
    , state(std::move(state))
    , snapshot(std::move(snapshot)) {}

    void Changed() {
        const auto id = this->request.load();
        if (id && !this->IsCurrent()) {
            if (auto mainDispatcher = this->mainDispatcher.lock()) {
                mainDispatcher->Cancel(id);
            }
        }
    }

    std::weak_ptr<musik::core::runtime::Dispatcher> mainDispatcher;
    std::shared_ptr<Scope> state;
    std::shared_ptr<const Scope::Value> snapshot;
    std::atomic<mc_request_id> request { 0 };
    Scope::RequestConnection subscription;
};
