#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/playback.h>

#include <musikcore/library.hpp>
#include <musikcore/subscriptions.hpp>
#include <mutex>
#include <thread>
#include <memory>
#include <vector>

#include "playback-destination.h"

struct TrackListData;

/* a caller's snapshot of the queue. when a user moves or removes a displayed row, the SDK
checks its session and queue version so an intervening edit cannot redirect the action to another track. */
struct mc_play_queue {
    std::shared_ptr<const TrackListData> tracks;
    std::weak_ptr<const void> lifetime;
    musik::core::StateVersion destinationVersion = {};
    musik::core::StateVersion connectionVersion = {};
    musik::core::StateVersion queueVersion = {};
    size_t currentIndex = SIZE_MAX;
    size_t retainedIndex = SIZE_MAX;
    bool shuffled = false;
};

namespace musik { namespace core { namespace audio {
    class LocalPlaybackService;
    class PlaybackEvents;
    struct LiveObserver;
    struct QueueObserver;
}}}

/* gives one SDK caller access to a shared playback session. each handle keeps its own callbacks,
so closing a window can unsubscribe that window while other callers keep using the same player. */
struct mc_playback final {
    static mc_result Open(musik::core::audio::LocalPlaybackService& service, mc_playback** out);

    static mc_result Open(const std::shared_ptr<musik::core::audio::PlaybackDestination>& destination, mc_playback** out);

    static mc_result ValidateCommand(mc_playback_command command, double value);

    ~mc_playback();
    mc_playback(const mc_playback&) = delete;
    mc_playback& operator=(const mc_playback&) = delete;

    template<class Operation> mc_result WithService(Operation&& operation) const;

    musik::core::StateVersion DestinationVersion() const {
        const auto route = this->destination.lock();
        return route ? route->SelectionVersion() : musik::core::StateVersion{};
    }

    mc_result SetQueueChangedCallback(mc_play_queue_changed_fn callback, void* data);

    mc_result SetChangedCallback(mc_playback_changed_fn callback, void* data, std::vector<mc_playback_event> filter);

private:
    mc_playback(musik::core::audio::LocalPlaybackService* service, std::weak_ptr<musik::core::audio::PlaybackEvents> events,
        std::weak_ptr<musik::core::audio::PlaybackDestination> destination = {});
    void OnQueueChanged();

    mc_result CheckSession() const;

    musik::core::audio::LocalPlaybackService* const localService;
    const std::weak_ptr<musik::core::audio::PlaybackDestination> destination;
    const std::thread::id owner;
    const std::weak_ptr<musik::core::audio::PlaybackEvents> events;
    std::mutex liveRegistrationMutex;
    std::shared_ptr<musik::core::audio::LiveObserver> liveObserver;
    std::shared_ptr<musik::core::audio::QueueObserver> queueObserver;
    musik::core::api::Subscriptions<>::Connection queueEdited;
    musik::core::api::Subscriptions<size_t, std::optional<musik::core::api::Track>>::Connection trackChanged;
};
