#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/playback.h>

#include <musikcore/library.hpp>
#include <musikcore/subscriptions.hpp>
#include <atomic>
#include <mutex>
#include <thread>
#include <stop_token>
#include <memory>
#include <vector>

namespace musik { namespace core { namespace audio {
    class LocalPlaybackService;
    class PlaybackDestination;
    class PlaybackEvents;
    struct LiveObserver;
    struct QueueObserver;
}}}

namespace musik::core::ffi::dispatch { class WeakContextRef; }

/* gives one SDK caller access to a shared playback session. each handle keeps its own callbacks,
so closing a window can unsubscribe that window while other callers keep using the same player. */
struct mc_playback final {
    static mc_result Open(const mc_context& context, musik::core::audio::LocalPlaybackService& service, mc_playback** out,
        std::stop_token stop = {});

    static mc_result Open(const mc_context& context, const std::shared_ptr<musik::core::audio::PlaybackDestination>& destination, mc_playback** out);

    static mc_result ValidateCommand(mc_playback_command command, double value);

    ~mc_playback();
    mc_playback(const mc_playback&) = delete;
    mc_playback& operator=(const mc_playback&) = delete;

    template<class Operation> mc_result WithService(Operation&& operation) const;

    musik::core::StateVersion DestinationVersion() const;

    mc_result SetQueueChangedCallback(mc_play_queue_changed_fn callback, void* data);

    mc_result SetChangedCallback(mc_playback_changed_fn callback, void* data, std::vector<mc_playback_event> filter);

private:
    mc_playback(const mc_context& context, musik::core::audio::LocalPlaybackService* service, std::weak_ptr<musik::core::audio::PlaybackEvents> events,
        const std::shared_ptr<musik::core::audio::PlaybackDestination>& destination = {}, std::stop_token stop = {});
    mc_result RunOnDispatcherSync(const std::function<mc_result()>& run) const;

    mc_result CheckSession() const;

    musik::core::audio::LocalPlaybackService* const localService;
    const std::weak_ptr<musik::core::audio::PlaybackDestination> destination;
    const std::shared_ptr<const std::atomic<musik::core::StateVersion>> selectionVersion;
    const std::shared_ptr<const musik::core::ffi::dispatch::WeakContextRef> contextRef;
    const std::stop_token stop;
    const std::thread::id owner;
    const std::weak_ptr<musik::core::audio::PlaybackEvents> events;
    std::mutex liveRegistrationMutex;
    std::shared_ptr<musik::core::audio::LiveObserver> liveObserver;
    std::shared_ptr<musik::core::audio::QueueObserver> queueObserver;
    musik::core::api::Subscriptions<>::Connection queueEdited;
    musik::core::api::Subscriptions<size_t, std::optional<musik::core::api::Track>>::Connection trackChanged;
};
