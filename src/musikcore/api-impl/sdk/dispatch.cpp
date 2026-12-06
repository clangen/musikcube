#include "context-internal.h"
#include "../common/error.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <future>

using namespace musik::core::ffi::dispatch;

namespace {
    /* the ABI-only target has no application logger during failed teardown. */
    [[noreturn]] void failPluginScope(const char* message) noexcept {
        std::fprintf(stderr, "musikcore fatal plugin request failure: %s\n", message);
        std::abort();
    }

    constexpr size_t max_requests = 64;

    auto find_request(mc_context &context, mc_request_id id) -> std::list<Request>::iterator {
        return std::find_if(context.work.requests.begin(), context.work.requests.end(),
            [id](const Request &request) { return request.id == id; });
    }

}

namespace musik::core::ffi::dispatch {
    WeakContextRef::LockedContext WeakContextRef::Lock() const {
        std::lock_guard refLock(mutex);
        if (!context) return {};
        return { context, std::unique_lock(context->mutex) };
    }

    WeakContextRef::Owner::~Owner() {
        std::lock_guard refLock(ref->mutex);
        std::lock_guard contextLock(ref->context->mutex);
        ref->context = nullptr;
    }

    bool select_wakeup(mc_context &context) {
        if (!context.dispatch.wakeup || context.stopping || context.dispatch.wakeupPending) return false;

        context.dispatch.wakeupPending = true;
        ++context.dispatch.wakeupsInFlight;
        return true;
    }

    void signal_host(mc_context &context) {
        musik::core::ffi::exception_barrier(nullptr, [&] {
            context.dispatch.wakeup(context.dispatch.wakeupData);
            return MC_OK;
        });

        /* Let shutdown proceed once the host hook returns. */
        std::lock_guard<std::mutex> lock(context.mutex);
        --context.dispatch.wakeupsInFlight;
        context.work.changed.notify_all();
    }

    bool is_dispatcher(const mc_context& context) {
        return context.dispatch.owner == std::thread::id {} || context.dispatch.owner == std::this_thread::get_id();
    }
}

namespace {
    void run_worker(mc_context &context) {
        std::unique_lock<std::mutex> lock(context.mutex);

        while (!context.stopping) {
            auto request = std::find_if(context.work.requests.begin(), context.work.requests.end(),
                [](const Request &entry) { return entry.state == RequestState::queued; });

            if (request == context.work.requests.end()) {
                context.work.changed.wait(lock);
                continue;
            }

            /* Cancellation may retire the entry while its work is running. */
            const auto id = request->id;
            auto work = std::move(request->work);
            request->state = RequestState::running;
            context.work.activeCancel = request->cancel;

            lock.unlock();
            const auto result = musik::core::ffi::exception_barrier(nullptr, work);
            work = nullptr;
            lock.lock();

            context.work.activeCancel.reset();

            /* Preserve the terminal result if cancellation won during execution. */
            request = find_request(context, id);
            if (request == context.work.requests.end() || request->state == RequestState::ready) continue;

            request->result = result;
            request->state = RequestState::ready;
            const bool notify = select_wakeup(context);

            lock.unlock();
            if (notify) signal_host(context);
            lock.lock();
        }
    }

    void enter_dispatch(mc_context& context) {
        context.dispatch.owner = std::this_thread::get_id();
        context.dispatch.active = true;
    }

    /* capture under the context mutex. an earlier callback in the batch can replace
    this registration and free its user data before the next event. */
    template<class Callback>
    auto captureCallback(std::mutex& mutex, const uint64_t& generation, Callback callback, void* data) {
        return [&mutex, &generation, captured = generation, callback, data](auto... args) {
            if (!callback) {
                return false;
            }
            {
                std::lock_guard lock(mutex);
                if (generation != captured) {
                    return false;
                }
            }
            musik::core::ffi::exception_barrier(nullptr, [&] {
                callback(data, args...);
                return MC_OK;
            });
            return true;
        };
    }

    void deliver_ready(mc_context &context, std::unique_lock<std::mutex> &lock) {
        /* Take the current batch so callbacks can enqueue work for a later dispatch. */
        decltype(context.dispatch.posts) posts;
        posts.swap(context.dispatch.posts);
        auto &ready = context.work.completionBatch;
        for (auto it = context.work.requests.begin(); it != context.work.requests.end();) {
            auto entry = it++;
            if (entry->state == RequestState::ready) ready.splice(ready.end(), context.work.requests, entry);
        }

        const auto notifyLibrary = captureCallback(context.mutex, context.library.generation,
            context.library.pending ? context.library.callback : nullptr, context.library.userData);
        const auto selectionChanged = context.library.selectionChanged;
        context.library.pending = false;
        context.library.selectionChanged = false;

        const auto notifyIndexer = captureCallback(context.mutex, context.indexer.generation,
            context.indexer.callback, context.indexer.userData);
        std::vector<std::pair<mc_indexer_event, int>> indexerEvents;
        indexerEvents.swap(context.indexer.events);

        const auto notifyPlaylist = captureCallback(context.mutex, context.playlists.generation,
            context.playlists.callback, context.playlists.userData);
        std::vector<std::pair<mc_playlist_event, int64_t>> playlistEvents;
        playlistEvents.swap(context.playlists.events);

        const auto notifyEqualizer = captureCallback(context.mutex, context.equalizer.generation,
            context.equalizer.pending ? context.equalizer.callback : nullptr, context.equalizer.userData);
        context.equalizer.pending = false;

        /* detach existing slots without allocating during dispatch. callbacks can
        register fresh slots without invalidating this delivery batch. */
        auto& notifications = context.dispatch.notificationBatch;
        notifications.splice(notifications.end(), context.dispatch.notifications);

        /* Rearm before invoking callbacks so concurrent producers can wake the next dispatch. */
        context.dispatch.wakeupPending = false;
        lock.unlock();

        for (auto& post : posts) {
            post();
        }

        for (auto it = notifications.begin(); it != notifications.end();) {
            if (const auto notification = it->lock()) {
                notification->Deliver();
                ++it;
            }
            else {
                it = notifications.erase(it);
            }
        }
        lock.lock();
        context.dispatch.notifications.splice(context.dispatch.notifications.end(), notifications);
        lock.unlock();

        notifyLibrary(selectionChanged);
        for (const auto& [event, progress] : indexerEvents) {
            if (!notifyIndexer(event, progress)) {
                break;
            }
        }
        for (const auto& [event, playlistId] : playlistEvents) {
            if (!notifyPlaylist(event, playlistId)) {
                break;
            }
        }
        notifyEqualizer();
        while (!ready.empty()) {
            /* remove the active callback first; a preceding callback may stop
            another plugin and cancel its remaining entries in this batch. */
            auto request = std::move(ready.front());
            ready.pop_front();
            musik::core::ffi::exception_barrier(nullptr, [&] {
                request.completion(request.result, request.user_data);
                return MC_OK;
            });
        }

        lock.lock();
        context.dispatch.active = false;
    }
}

void musik::core::ffi::wake_context(mc_context& context) {
    bool notify;
    {
        std::lock_guard<std::mutex> lock(context.mutex);
        notify = select_wakeup(context);
    }
    if (notify) {
        signal_host(context);
    }
}

namespace musik { namespace core { namespace ffi {
    mc_result submit_request(mc_context *context, std::function<mc_result()> work,
        RequestCompletion completion, void *user_data, mc_request_id *out_request,
        std::shared_ptr<std::atomic_bool> cancel, RequestEffect effect, const void* owner,
        std::function<void()> cancel_external)
    {
        return exception_barrier(nullptr, [&]() -> mc_result {
            if (!out_request) return MC_ERROR_INVALID_ARGUMENT;
            *out_request = 0;
            if (!context || !work || !completion) return MC_ERROR_INVALID_ARGUMENT;

            std::lock_guard<std::mutex> lock(context->mutex);
            if (context->stopping) return MC_ERROR_BUSY;
            if (context->work.requests.size() >= max_requests || !context->work.nextId) return MC_ERROR_QUEUE_FULL;

            /* Reserve the completion slot before publishing the request ID. */
            if (!context->work.worker.joinable()) context->work.worker = std::thread(run_worker, std::ref(*context));
            const auto id = context->work.nextId;
            context->work.requests.push_back({ id, std::move(work), std::move(completion), user_data,
                RequestState::queued, MC_OK, std::move(cancel), effect, false, owner, std::move(cancel_external) });

            *out_request = id;
            ++context->work.nextId;
            context->work.changed.notify_all();
            return MC_OK;
        });
    }

    mc_result reserve_external_request(mc_context *context, RequestCompletion completion,
        void *user_data, mc_request_id *out_request, std::function<void(mc_result)> &finish, RequestEffect effect,
        std::shared_ptr<std::atomic_bool> cancel, const void* owner, std::function<void()> cancel_external) {
        std::lock_guard<std::mutex> lock(context->mutex);
        if (context->stopping) return MC_ERROR_BUSY;
        if (context->work.requests.size() >= max_requests || !context->work.nextId) return MC_ERROR_QUEUE_FULL;

        const auto id = context->work.nextId;
        const auto contextRef = context->WeakRef();
        finish = [contextRef, id](mc_result result) {
            auto [context, lock] = contextRef->Lock();
            if (!context) return;
            const auto request = find_request(*context, id);
            if (request == context->work.requests.end() || request->state != RequestState::running) return;

            request->result = result;
            request->state = RequestState::ready;
            const bool notify = select_wakeup(*context);

            /* Shutdown waits for the selected wakeup before destroying host state. */
            lock.unlock();

            if (notify) {
                signal_host(*context);
            }
        };

        context->work.requests.push_back({ id, {}, std::move(completion), user_data, RequestState::running, MC_OK,
            std::move(cancel), effect, true, owner, std::move(cancel_external) });
        *out_request = id;
        ++context->work.nextId;
        return MC_OK;
    }

    void cancel_owned_requests(mc_context& context, const void* owner) noexcept {
        std::list<Request> requests;
        {
            std::lock_guard<std::mutex> lock(context.mutex);
            if (!is_dispatcher(context)) {
                failPluginScope("requests cancelled on the wrong thread");
            }
            const auto detach = [&](std::list<Request>& source) {
                for (auto it = source.begin(); it != source.end();) {
                    auto current = it++;
                    if (current->owner != owner) {
                        continue;
                    }
                    if (current->state != RequestState::ready) {
                        current->result = MC_ERROR_CANCELLED;
                        if (current->cancel) {
                            current->cancel->store(true);
                        }
                    }
                    requests.splice(requests.end(), source, current);
                }
            };
            detach(context.work.requests);
            detach(context.work.completionBatch);
        }
        for (auto& request : requests) {
            try {
                if (request.cancel_external) {
                    request.cancel_external();
                }
                request.completion(request.result, request.user_data);
            }
            catch (...) {
                failPluginScope("request cancellation or completion failed");
            }
        }
    }

} } }

namespace {
    /* owns a dispatch callback without retaining the context or its publisher.
    registration, removal, and delivery share the host thread; Notify may run
    on a producer thread after either owner has begun shutdown. */
    class ExternalNotification final : public musik::core::ffi::ContextNotification {
    public:
        ExternalNotification(std::function<void()> callback, std::function<void()> wake)
            : callback(std::move(callback)), wake(std::move(wake)) {}

        void Notify() override {
            if (this->active.load()) {
                this->pending.store(true);
                this->wake();
            }
        }

        void Deactivate() override {
            this->active.store(false);
            this->pending.store(false);
        }

        void Deliver() override {
            if (this->active.load() && this->pending.exchange(false)) {
                musik::core::ffi::exception_barrier(nullptr, [&] {
                    this->callback();
                    return MC_OK;
                });
            }
        }

    private:
        const std::function<void()> callback;
        const std::function<void()> wake;
        std::atomic<bool> active { true };
        std::atomic<bool> pending { false };
    };
}

mc_result musik::core::ffi::create_context_notification(mc_context* context,
    std::function<void()> callback, std::shared_ptr<ContextNotification>& notification)
{
    if (!context || !callback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        std::lock_guard<std::mutex> lock(context->mutex);
        if (context->stopping) {
            return MC_ERROR_BUSY;
        }
        const auto thread = std::this_thread::get_id();
        if (!is_dispatcher(*context)) {
            return MC_ERROR_WRONG_THREAD;
        }
        const auto contextRef = context->WeakRef();
        auto wake = [contextRef] {
            auto [context, lock] = contextRef->Lock();
            if (!context) {
                return;
            }
            const bool notify = select_wakeup(*context);
            lock.unlock();

            if (notify) {
                signal_host(*context);
            }
        };
        auto next = std::make_shared<ExternalNotification>(std::move(callback), std::move(wake));
        context->dispatch.notifications.remove_if([](const std::weak_ptr<ContextNotification>& weak) { return weak.expired(); });
        context->dispatch.notifications.push_back(next);
        context->dispatch.owner = thread;
        notification = std::move(next);
        return MC_OK;
    });
}

namespace {
    mc_result enqueuePost(mc_context& context, std::unique_lock<std::mutex>& lock, std::function<void()> post) {
        if (context.dispatch.posts.size() >= max_requests) {
            return MC_ERROR_QUEUE_FULL;
        }
        context.dispatch.posts.push_back(std::move(post));
        const bool notify = select_wakeup(context);
        lock.unlock();
        if (notify) {
            signal_host(context);
        }
        return MC_OK;
    }
}

mc_result MC_CALL mc_context_post_async(mc_context* context, mc_dispatch_fn callback, void* userData) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!context || !callback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::unique_lock lock(context->mutex);
        if (context->stopping) {
            return MC_ERROR_BUSY;
        }
        return enqueuePost(*context, lock, [callback, userData] {
            musik::core::ffi::exception_barrier(nullptr, [&] { return callback(userData); });
        });
    });
}

mc_result musik::core::ffi::dispatch::run_sync(
    const std::shared_ptr<const WeakContextRef>& contextRef, const std::function<mc_result()>& run, std::stop_token stop)
{
    auto [context, lock] = contextRef->Lock();
    if (!context) {
        return MC_ERROR_NOT_FOUND;
    }
    if (context->stopping || context->dispatch.owner == std::thread::id {}) {
        return MC_ERROR_BUSY;
    }

    const auto invoke = [&] { return musik::core::ffi::exception_barrier(nullptr, run); };
    if (is_dispatcher(*context)) {
        const bool active = std::exchange(context->dispatch.active, true);
        lock.unlock();
        const auto result = invoke();
        lock.lock();
        context->dispatch.active = active;
        return result;
    }
    /* a remote can be reloaded while its worker waits here. cancellation and
    dispatch compete to finish the call once. a cancelled post may still be in
    the dispatcher's current batch, so it must never touch the caller again. */
    struct Pending {
        std::atomic_flag claimed {};
        std::promise<mc_result> result;
    };
    auto pending = std::make_shared<Pending>();
    auto result = pending->result.get_future();
    std::stop_callback cancel(stop, [pending] {
        if (!pending->claimed.test_and_set()) pending->result.set_value(MC_ERROR_CANCELLED);
    });
    if (stop.stop_requested()) return MC_ERROR_CANCELLED;
    const auto status = enqueuePost(*context, lock, [pending, invoke] {
        if (!pending->claimed.test_and_set()) pending->result.set_value(invoke());
    });
    return status == MC_OK ? result.get() : status;
}

mc_result MC_CALL mc_context_post_sync(mc_context* context, mc_dispatch_fn callback, void* userData) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!context || !callback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return run_sync(context->WeakRef(), [&] { return callback(userData); });
    });
}

mc_result MC_CALL mc_context_dispatch(mc_context *context) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!context) return MC_ERROR_INVALID_ARGUMENT;

        std::unique_lock<std::mutex> lock(context->mutex);
        if (!is_dispatcher(*context)) {
            return MC_ERROR_WRONG_THREAD;
        }
        if (context->dispatch.active) {
            return MC_ERROR_BUSY;
        }
        enter_dispatch(*context);
        auto* runtime = context->stopping ? nullptr : context->runtime.get();
        mc_result status = MC_OK;
        if (runtime) {
            lock.unlock();
            status = musik::core::ffi::exception_barrier(nullptr, [&] {
                runtime->Dispatch();
                return MC_OK;
            });
            lock.lock();
        }
        deliver_ready(*context, lock);
        lock.unlock();
        if (runtime) {
            runtime->AcknowledgeDispatch();
        }
        return status;
    });
}

namespace {
    mc_result cancelRequest(const std::shared_ptr<const WeakContextRef>& contextRef, mc_request_id id) {
        return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
            auto [context, lock] = contextRef->Lock();
            if (!context || !id) {
                return MC_ERROR_NOT_FOUND;
            }
            const auto request = find_request(*context, id);
            if (request == context->work.requests.end() || request->state == RequestState::ready) {
                return MC_ERROR_NOT_FOUND;
            }

            if (request->state == RequestState::running && request->effect == musik::core::ffi::RequestEffect::Mutation)
            {
                return MC_ERROR_IN_FLIGHT;
            }

            /* copy the hook before changing state; it runs outside the context lock. */
            const auto cancelExternal = request->cancel_external;
            /* Select the terminal result under lock, then notify the host outside it. */
            request->state = RequestState::ready;
            request->result = MC_ERROR_CANCELLED;
            if (request->cancel) {
                request->cancel->store(true);
            }
            const bool notify = select_wakeup(*context);

            lock.unlock();

            if (cancelExternal) {
                cancelExternal();
            }
            if (notify) {
                signal_host(*context);
            }
            return MC_OK;
        });
    }

}

mc_result MC_CALL mc_request_cancel(mc_context* context, mc_request_id id) {
    if (!context || !id) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return cancelRequest(context->WeakRef(), id);
}

std::function<void()> musik::core::ffi::make_request_canceller(mc_context* context, mc_request_id id) {
    return [contextRef = context->WeakRef(), id] {
        cancelRequest(contextRef, id);
    };
}

mc_result MC_CALL mc_context_shutdown(mc_context *context) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!context) return MC_ERROR_INVALID_ARGUMENT;

        std::unique_lock<std::mutex> lock(context->mutex);
        if (!is_dispatcher(*context)) {
            return MC_ERROR_WRONG_THREAD;
        }
        if (context->dispatch.active) {
            return MC_ERROR_BUSY;
        }
        std::vector<std::function<void()>> cancelHooks;
        /* reserve before claiming dispatch so shutdown can retry if allocation fails. */
        cancelHooks.reserve(context->work.requests.size());
        enter_dispatch(*context);
        context->stopping = true;
        for (const auto& weak : context->dispatch.notifications) {
            if (const auto notification = weak.lock()) {
                notification->Deactivate();
            }
        }
        if (context->work.activeCancel) {
            context->work.activeCancel->store(true);
        }

        /* Preserve terminal results already selected and cancel everything else. */
        for (auto &request : context->work.requests) {
            if (request.state == RequestState::ready) continue;
            if (request.state == RequestState::running &&
                request.effect == musik::core::ffi::RequestEffect::Mutation)
            {
                if (!request.external) {
                    continue; /* Join the worker and deliver the actual write result. */
                }
                request.result = MC_ERROR_OUTCOME_UNKNOWN;
            }
            else {
                request.result = MC_ERROR_CANCELLED;
                if (request.cancel) {
                    request.cancel->store(true);
                }
            }
            request.state = RequestState::ready;
            if (request.cancel_external) {
                cancelHooks.push_back(std::move(request.cancel_external));
            }
        }
        context->work.changed.notify_all();

        /* a plugin or worker being joined below may be waiting for its post.
        finish accepted calls while their services and plugin code are still alive. */
        decltype(context->dispatch.posts) posts;
        posts.swap(context->dispatch.posts);
        lock.unlock();
        for (auto& post : posts) {
            post();
        }
        for (const auto& cancel : cancelHooks) {
            try {
                cancel();
            }
            catch (...) {
                failPluginScope("request cancellation hook failed during shutdown");
            }
        }
        if (context->work.worker.joinable()) {
            context->work.worker.join();
        }
        const auto stopped = musik::core::ffi::exception_barrier(nullptr, [&] {
            if (context->runtime) {
                context->runtime->Stop();
            }
            return MC_OK;
        });
        lock.lock();
        context->work.changed.wait(lock, [&] { return context->dispatch.wakeupsInFlight == 0; });

        deliver_ready(*context, lock);
        return stopped;
    });
}
