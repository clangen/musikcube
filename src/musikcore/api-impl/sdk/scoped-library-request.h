#pragma once

#include <musikcore/library/LibraryScopeState.h>
#include <musikcore/library.h>
#include "request.h"

/* keeps cancellation connected until delivery. callbacks acquire shared ownership
before touching request state, including during reentrant disconnect. */
class ScopedLibraryRequest {
    using Scope = musik::core::library::LibraryScopeState;

public:
    static std::shared_ptr<ScopedLibraryRequest> Create(
        std::shared_ptr<Scope> state, std::shared_ptr<const Scope::Value> snapshot) {
        auto request =
            std::shared_ptr<ScopedLibraryRequest>(new ScopedLibraryRequest(std::move(state), std::move(snapshot)));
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

    mc_result CompletionStatus(mc_result result) const {
        return this->state->AdmitCompletion(this->snapshot) ? result : MC_ERROR_CANCELLED;
    }

    void Bind(mc_context* context, mc_request_id request) {
        try {
            auto cancel = std::make_shared<const std::function<void()>>(
                musik::core::ffi::make_request_canceller(context, request));
            {
                std::lock_guard lock(this->mutex);
                this->cancel = std::move(cancel);
            }
            this->Changed();
        }
        catch (const std::bad_alloc&) {
            /* admission already succeeded. finish through cancellation rather
            than reporting rejection while a callback is still pending. */
            mc_request_cancel(context, request);
        }
    }

private:
    ScopedLibraryRequest(std::shared_ptr<Scope> state, std::shared_ptr<const Scope::Value> snapshot)
    : state(std::move(state))
    , snapshot(std::move(snapshot)) {}

    void Changed() {
        if (this->IsCurrent()) {
            return;
        }
        std::shared_ptr<const std::function<void()>> cancel;
        {
            std::lock_guard lock(this->mutex);
            cancel = this->cancel;
        }
        if (cancel) {
            (*cancel)();
        }
    }

    std::shared_ptr<Scope> state;
    std::shared_ptr<const Scope::Value> snapshot;
    std::mutex mutex;
    std::shared_ptr<const std::function<void()>> cancel;
    Scope::RequestConnection subscription;
};
