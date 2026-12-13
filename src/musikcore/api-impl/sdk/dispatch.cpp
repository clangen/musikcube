#include "context-internal.h"
#include "../common/error.h"
#include <musikcore/common/Contract.h>
#include <utility>

using namespace musik::core::ffi;

namespace {
    /* Holds the events ready for one pass through the main dispatcher.
       Collect them under the context lock, then release it so callbacks can
       call back into the SDK. */
    struct ServiceEvents {
        decltype(mc_context::indexer.events) indexer;
        decltype(mc_context::playlists.events) playlists;
        decltype(mc_context::library.events) library;
        decltype(mc_context::equalizer.pending) equalizer;

        void Collect(mc_context& context) {
            std::lock_guard lock(context.mutex);
            auto& notifications = context.notificationBatch;
            notifications.splice(notifications.end(), context.notifications);
            indexer.swap(context.indexer.events);
            playlists.swap(context.playlists.events);
            library.swap(context.library.events);
            equalizer = std::exchange(context.equalizer.pending, {});
            context.playlists.deliverBatch = !playlists.empty();
        }

        void Notify(mc_context& context) {
            auto& notifications = context.notificationBatch;
            for (auto it = notifications.begin(); it != notifications.end();) {
                if (auto notification = it->lock()) {
                    notification->Deliver();
                    ++it;
                }
                else it = notifications.erase(it);
            }
            {
                std::lock_guard lock(context.mutex);
                context.notifications.splice(context.notifications.end(), notifications);
            }
            for (const auto& [listeners, event] : library) {
                listeners(&event);
            }
            for (const auto& [listeners, event] : indexer) {
                listeners(&event);
            }
            for (const auto& [listeners, event] : playlists) {
                if (!context.playlists.deliverBatch) {
                    break;
                }
                listeners(&event);
            }
            if (equalizer) {
                const mc_equalizer_event event { sizeof(mc_equalizer_event), MC_EQUALIZER_CHANGED, {} };
                equalizer(&event);
            }
        }
    };

    auto serviceNotifications(mc_context* context) {
        return [context] {
            /* notify observers of a write before delivering its completion. */
            ServiceEvents events;
            events.Collect(*context);
            events.Notify(*context);
        };
    }

    /* Lets another thread wake the main dispatcher to run an observer's callback.
       For example, if a remote session changes state several times before the
       dispatcher runs, its observer gets one callback with the latest state. */
    class ExternalNotification final : public ContextNotification {
    public:
        ExternalNotification(std::weak_ptr<musik::core::runtime::Dispatcher> mainDispatcher, std::function<void()> callback)
            : mainDispatcher(std::move(mainDispatcher)), callback(std::move(callback)) {}

        void Notify() override {
            if (active && !pending.exchange(true)) {
                if (auto target = this->mainDispatcher.lock()) {
                    target->Wake();
                }
            }
        }

        void Deactivate() override {
            active = false;
            /* a callback may remove itself. a different thread destroying its data
               must wait for a callback that already started on the dispatcher. */
            if (const auto owner = mainDispatcher.lock(); owner && !owner->IsOwner()) {
                delivering.wait(true);
            }
        }

        void Deliver() override {
            delivering = true;
            if (active && pending.exchange(false)) {
                exception_barrier(nullptr, [&] { callback(); return MC_OK; });
            }
            delivering = false;
            delivering.notify_all();
        }

    private:
        std::weak_ptr<musik::core::runtime::Dispatcher> mainDispatcher;
        std::function<void()> callback;
        std::atomic<bool> active{true};
        std::atomic<bool> delivering{false};
        std::atomic<bool> pending{false};
    };
}

mc_result musik::core::ffi::create_context_notification(mc_context* context,
    std::function<void()> callback, std::shared_ptr<ContextNotification>& notification)
{
    if (!context || !callback) return MC_ERROR_INVALID_ARGUMENT;
    return exception_barrier(nullptr, [&]() -> mc_result {
        auto set = [&]() -> mc_result {
            std::lock_guard lock(context->mutex);
            if (context->mainDispatcher->IsStopping()) return MC_ERROR_BUSY;
            auto next = std::make_shared<ExternalNotification>(context->mainDispatcher, std::move(callback));
            context->notifications.remove_if([](const auto& weak) { return weak.expired(); });
            context->notifications.push_back(next);
            notification = std::move(next);
            return MC_OK;
        };
        return context->mainDispatcher->Call(set);
    });
}

mc_result MC_CALL mc_context_post_async(mc_context* context, mc_dispatch_fn callback, void* userData) {
    if (!context || !callback) return MC_ERROR_INVALID_ARGUMENT;
    return exception_barrier(nullptr, [&] {
        return context->mainDispatcher->Post([callback, userData] {
            exception_barrier(nullptr, [&] { return callback(userData); });
        });
    });
}

mc_result MC_CALL mc_context_bind_dispatcher(mc_context* context) {
    if (!context) return MC_ERROR_INVALID_ARGUMENT;
    return context->mainDispatcher->IsStopping() ? MC_ERROR_BUSY : context->mainDispatcher->Bind();
}

mc_result MC_CALL mc_context_post_sync(mc_context* context, mc_dispatch_fn callback, void* userData) {
    if (!context || !callback) return MC_ERROR_INVALID_ARGUMENT;
    return exception_barrier(nullptr, [&] { return context->mainDispatcher->Call([&] { return callback(userData); }); });
}

mc_result MC_CALL mc_context_dispatch(mc_context* context) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&] {
        return context->mainDispatcher->Dispatch(serviceNotifications(context));
    });
}

mc_result MC_CALL mc_context_wait_and_dispatch(mc_context* context) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&] {
        return context->mainDispatcher->WaitAndDispatch(serviceNotifications(context));
    });
}

mc_result MC_CALL mc_request_wait(mc_context* context, mc_request_id request) {
    if (!context || !request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&] {
        return context->mainDispatcher->WaitAndDispatch(serviceNotifications(context), request);
    });
}

mc_result MC_CALL mc_request_cancel(mc_context* context, mc_request_id request) {
    if (!context || !request) return MC_ERROR_INVALID_ARGUMENT;
    return exception_barrier(nullptr, [&] { return context->mainDispatcher->Cancel(request); });
}

mc_result MC_CALL mc_context_shutdown(mc_context* context) {
    if (!context) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&] {
        auto stop = [&] {
            const auto reads = context->libraryReadDispatcher.Shutdown();
            musik::contract::Assert(reads == MC_OK, "library read dispatcher failed to stop");
            const auto io = context->blockingIoDispatcher.Shutdown();
            musik::contract::Assert(io == MC_OK, "blocking I/O dispatcher failed to stop");
            for (const auto& weak : context->notifications) {
                if (auto notification = weak.lock()) {
                    notification->Deactivate();
                }
            }
            if (context->runtime) {
                context->runtime->Stop();
            }
            ServiceEvents events;
            events.Collect(*context);
            events.Notify(*context);
        };
        return context->mainDispatcher->Shutdown(stop);
    });
}
