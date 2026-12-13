#pragma once

#include <musikcore/message.hpp>
#include <musikcore/playback.h>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace musik { namespace core { namespace audio {
    struct LiveObserver;

    /* delivers playback changes to interested SDK callers on the session's owner thread.
    for example, a volume change lets a UI refresh its slider on the next dispatch.
    closing the session removes notifications that are still waiting for delivery. */
    class PlaybackEvents final : public runtime::IMessageTarget {
    public:
        explicit PlaybackEvents(runtime::IMessageQueue& queue);
        ~PlaybackEvents() override;

        bool IsOwnerThread() const { return std::this_thread::get_id() == owner; }
        bool IsActive() const { return active.load(); }
        void Close();
        std::shared_ptr<LiveObserver> Subscribe(mc_playback_changed_fn callback, void* data,
            std::vector<mc_playback_event_type> filter = {});
        void Notify(mc_playback_event_type event);
        /* Forward an event already dispatched to the owner thread. */
        void DeliverOnOwner(mc_playback_event_type event);
        void Post(std::function<void()> deliver);

    private:
        void NotifyObservers(mc_playback_event_type event, bool dispatched);
        void ProcessMessage(runtime::IMessage& message) override;

        const std::thread::id owner = std::this_thread::get_id();
        runtime::IMessageQueue& queue;
        std::atomic<bool> active { true };
        std::mutex mutex;
        std::vector<std::weak_ptr<LiveObserver>> observers;
    };
}}}
