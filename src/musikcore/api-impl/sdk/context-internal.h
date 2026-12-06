#pragma once

#include "media-session.h"
#include "library-handles.h"
#include <musikcore/context.h>
#include <musikcore/equalizer.h>
#include "request.h"
#include <atomic>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <stop_token>
#include <utility>
#include <vector>

namespace musik::core::ffi::dispatch {
    enum class RequestState { queued, running, ready };

    class WeakContextRef final {
    public:
        class Owner {
        public:
            explicit Owner(mc_context& context) : ref(new WeakContextRef(context)) {}
            Owner(const Owner&) = delete;
            Owner& operator=(const Owner&) = delete;
            ~Owner();

            std::shared_ptr<const WeakContextRef> Get() const { return ref; }

        private:
            const std::shared_ptr<WeakContextRef> ref;
        };

        struct LockedContext {
            mc_context* context;
            std::unique_lock<std::mutex> lock;
        };

        /* a successful lookup holds the context mutex. destruction waits for
        this lock before clearing the pointer. */
        [[nodiscard]] LockedContext Lock() const;

    private:
        explicit WeakContextRef(mc_context& context) : context(&context) {}

        mutable std::mutex mutex;
        mc_context* context;
    };

    struct Request {
        mc_request_id id;
        std::function<mc_result()> work;
        musik::core::ffi::RequestCompletion completion;
        void *user_data;
        RequestState state;
        mc_result result;
        std::shared_ptr<std::atomic_bool> cancel;
        musik::core::ffi::RequestEffect effect;
        bool external;
        const void* owner;
        std::function<void()> cancel_external;
    };
}

struct mc_context {
    mc_context(std::string plugins, mc_wakeup_fn signal, void *signal_data,
        musik::core::ffi::TrackQueryLimits query_limits, mc_services services)
    : plugin_directory(std::move(plugins))
    , track_query_limits(query_limits)
    , services(services)
    {
        dispatch.wakeup = signal;
        dispatch.wakeupData = signal_data;
    }

    std::string plugin_directory;
    const musik::core::ffi::TrackQueryLimits track_query_limits;
    const mc_services services;
    mutable std::mutex mutex;
    bool stopping = false;

    struct DispatchState {
        std::thread::id owner;
        mc_wakeup_fn wakeup;
        void *wakeupData;
        bool wakeupPending = false;
        size_t wakeupsInFlight = 0;
        bool active = false;
        std::vector<std::function<void()>> posts;
        std::list<std::weak_ptr<musik::core::ffi::ContextNotification>> notifications;
        std::list<std::weak_ptr<musik::core::ffi::ContextNotification>> notificationBatch;
    } dispatch;

    struct WorkState {
        std::list<musik::core::ffi::dispatch::Request> requests;
        std::list<musik::core::ffi::dispatch::Request> completionBatch;
        std::thread worker;
        std::condition_variable changed;
        std::shared_ptr<std::atomic_bool> activeCancel;
        mc_request_id nextId = 1;
    } work;

    struct LibraryState {
        std::shared_ptr<const musik::core::library::Library> view;
        musik::core::ffi::LibraryStatus status;
        mc_library_changed_fn callback = nullptr;
        void* userData = nullptr;
        uint64_t generation = 0;
        bool pending = false;
        bool selectionChanged = false;
    } library;

    struct IndexerState {
        mc_indexer_event_fn callback = nullptr;
        void* userData = nullptr;
        uint64_t generation = 0;
        std::vector<std::pair<mc_indexer_event, int>> events;
    } indexer;

    struct PlaylistState {
        mc_playlist_changed_fn callback = nullptr;
        void* userData = nullptr;
        uint64_t generation = 0;
        std::vector<std::pair<mc_playlist_event, int64_t>> events;
    } playlists;

    struct EqualizerState {
        mc_equalizer_changed_fn callback = nullptr;
        void* userData = nullptr;
        uint64_t generation = 0;
        bool pending = false;
    } equalizer;

    auto WeakRef() const { return weakRefOwner.Get(); }

    /* members are destroyed in reverse order. expire weak references before
    tearing down the runtime, while the context mutex is still alive. */
    std::unique_ptr<musik::core::ffi::ContextRuntime> runtime;

private:
    musik::core::ffi::dispatch::WeakContextRef::Owner weakRefOwner{*this};
};

namespace musik::core::ffi::dispatch {
    mc_result run_sync(const std::shared_ptr<const WeakContextRef>& contextRef, const std::function<mc_result()>& run,
        std::stop_token stop = {});
    bool is_dispatcher(const mc_context& context);
    bool select_wakeup(mc_context& context);
    void signal_host(mc_context& context);
}
