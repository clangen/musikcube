#pragma once

#include "media-session.h"
#include "../common/subscription-handle.h"
#include "library-handles.h"
#include <musikcore/context.h>
#include <musikcore/library/LocalLibraries.h>
#include <musikcore/equalizer.h>
#include <musikcore/indexer.h>
#include <musikcore/player.h>
#include <musikcore/runtime/Dispatcher.h>
#include <musikcore/runtime/ContextManagedServices.h>
#include <atomic>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <stop_token>
#include <utility>
#include <vector>

namespace musik { namespace core { namespace ffi {
    /* routes a coalesced external event to its context's dispatcher. publishers
    may outlive the context; deactivation discards queued delivery. */
    class ContextNotification {
    public:
        virtual ~ContextNotification() = default;
        virtual void Notify() = 0;
        virtual void Deactivate() = 0;
        virtual void Deliver() = 0;
    };

    mc_result create_context_notification(mc_context* context, std::function<void()> callback,
        std::shared_ptr<ContextNotification>& notification);
} } }

struct mc_context {
    struct TrackQueryLimits {
        size_t default_limit;
        size_t max_limit;
        size_t max_fields;
    };

    mc_context(std::string plugins, mc_wakeup_fn signal, void *signal_data,
        TrackQueryLimits query_limits, mc_services services)
    : plugin_directory(std::move(plugins))
    , track_query_limits(query_limits)
    , services(services)
    {
        if (signal) {
            this->mainDispatcher->SetWakeup([signal, signal_data] { signal(signal_data); });
        }
    }

    std::string plugin_directory;
    const TrackQueryLimits track_query_limits;
    const mc_services services;
    mutable std::mutex mutex;
    /* Runs on the thread the host binds to this context. */
    std::shared_ptr<musik::core::runtime::Dispatcher> mainDispatcher = std::make_shared<musik::core::runtime::Dispatcher>("main");
    musik::core::runtime::Dispatcher blockingIoDispatcher{"blocking-io"};

    std::list<std::weak_ptr<musik::core::ffi::ContextNotification>> notifications;
    /* Reuse this list so delivering ready notifications never has to allocate. */
    decltype(notifications) notificationBatch;

    musik::core::library::LocalLibraries localLibraries {
        this->mainDispatcher, (this->services & MC_SERVICE_INDEXER) != 0
    };
    musik::core::library::Library::Shared defaultLocalLibrary;

    struct LibraryState {
        std::stop_source selectionChangedStop{std::nostopstate};
        std::shared_ptr<const musik::core::library::Library> library;
        musik::core::ffi::LibraryStatus status;
        musik::core::api::Subscriptions<const mc_library_event*> subscribers;
        std::vector<std::pair<decltype(subscribers)::Delivery, mc_library_event>> events;
    } libraryState;

    using IndexerListeners = musik::core::api::Subscriptions<const mc_indexer_event*>;
    std::vector<std::pair<IndexerListeners::Delivery, mc_indexer_event>> indexerEvents;

    struct PlaylistState {
        using Subscribers = musik::core::api::Subscriptions<const mc_playlist_event*>;

        musik::core::api::Subscriptions<int, int64_t>::Connection changes;
        std::atomic<bool> deliverBatch { false };
        const std::shared_ptr<Subscribers> subscribers = std::make_shared<Subscribers>();
        std::vector<std::pair<Subscribers::Delivery, mc_playlist_event>> events;
    } playlists;

    struct EqualizerState {
        musik::core::api::Subscriptions<const mc_equalizer_event*> subscribers;
        decltype(subscribers)::Delivery pending;
    } equalizer;

    void PublishEqualizerEvent();

#ifndef MUSIKCORE_ABI_TEST_WITHOUT_MANAGED_SERVICES
    std::unique_ptr<musik::core::ffi::ContextManagedServices> managed;
#endif

    void StopServices() {
#ifndef MUSIKCORE_ABI_TEST_WITHOUT_MANAGED_SERVICES
        if (this->managed) {
            this->managed->Stop();
            return;
        }
#endif
        this->localLibraries.Shutdown(nullptr);
    }

    template<class Operation>
    mc_result CallOnContextThread(const Operation& operation) const {
        if (!this->mainDispatcher->IsBound()) {
            return MC_ERROR_UNSUPPORTED;
        }
        return this->mainDispatcher->Call([&] {
#ifdef MUSIKCORE_ABI_TEST_WITHOUT_MANAGED_SERVICES
            return MC_ERROR_UNSUPPORTED;
#else
            return this->managed ? operation(*this->managed) : MC_ERROR_UNSUPPORTED;
#endif
        });
    }
};

namespace musik { namespace core { namespace ffi {
    decltype(mc_context::playlists.changes) observe_playlists(mc_context& context, const library::Library::Shared& library);
    void publish_playlist_event(mc_context& context, const library::Library* source, mc_playlist_event_type event,
        int64_t playlistId, mc_context::PlaylistState::Subscribers::Delivery listeners);
} } }
