#pragma once

#include "query/LibraryQueryScope.h"
#include <musikcore/subscriptions.hpp>

namespace musik { namespace core { namespace library {
    /* mutable selection belongs to the instance; queries retain immutable values. */
    class LibraryScopeState {
    public:
        using Value = musik::core::library::query::LibraryQueryScope;
        using RequestConnection = musik::core::api::Subscriptions<>::Connection;

        std::shared_ptr<const Value> Capture() const {
            std::lock_guard lock(this->mutex);
            return this->current;
        }

        bool IsCurrent(const std::shared_ptr<const Value>& snapshot) const {
            std::lock_guard lock(this->mutex);
            return snapshot == this->current;
        }

        /* this check is the completion admission point, ordered with replacement. */
        bool AdmitCompletion(const std::shared_ptr<const Value>& snapshot) const { return this->IsCurrent(snapshot); }

        void Replace(Value value) {
            auto replacement = std::make_shared<const Value>(std::move(value));
            {
                std::lock_guard lock(this->mutex);
                if (replacement->SourceIds() == this->current->SourceIds()) {
                    return;
                }
                this->current = std::move(replacement);
            }

            /* cancel stale work before observers submit requests for the new selection. */
            this->requests.Publish();
            this->changes.Publish();
        }

        RequestConnection SubscribeRequests(std::function<void()> callback) {
            return this->requests.Subscribe(std::move(callback));
        }

        RequestConnection SubscribeChanges(std::function<void()> callback) {
            return this->changes.Subscribe(std::move(callback));
        }

    private:
        mutable std::mutex mutex;
        std::shared_ptr<const Value> current = std::make_shared<const Value>();
        musik::core::api::Subscriptions<> requests;
        musik::core::api::Subscriptions<> changes;
    };
} } }
