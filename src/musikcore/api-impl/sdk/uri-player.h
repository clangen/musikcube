#pragma once

#include <musikcore/audio/PlaybackWorkers.h>
#include <musikcore/message.hpp>
#include <optional>
#include <musikcore/player.h>
#include "../common/subscription-handle.h"

namespace musik { namespace core { namespace ffi {
    enum class PlayerCommand { Pause, Resume, Stop, Seek, Volume };

    /* one independently controlled URI and its playback workers. */
    class UriPlayer final : public runtime::IMessageTarget, private audio::Player::EventListener {
    public:
        /* a queue-less session exposes state through snapshots only. */
        explicit UriPlayer(std::shared_ptr<runtime::IMessageQueue> queue = {});
        ~UriPlayer() override;
        mc_result Close();
        bool IsActive() const { return this->active.load(); }
        void Shutdown();
        mc_result Play(const char* path);
        mc_result Control(PlayerCommand command, double value);
        mc_result Snapshot(mc_player_snapshot& result) const;
        mc_result Subscribe(mc_player_changed_fn callback, void* data, mc_subscription** out);
        UriPlayer(const UriPlayer&) = delete;
        UriPlayer& operator=(const UriPlayer&) = delete;

    private:
        static constexpr int Changed = 1;
        void ProcessMessage(runtime::IMessage& message) override;
        void StopTrack();
        void OnPlayerBuffered(audio::Player* sender) override;
        void OnPlayerStarted(audio::Player* sender) override;
        void OnPlayerFinished(audio::Player* sender) override;
        void OnPlayerFailed(audio::Player* sender, audio::StreamState) override;
        void Finish(audio::Player* sender, mc_player_state terminal);
        void Notify();

        const std::shared_ptr<runtime::IMessageQueue> queue;
        std::shared_ptr<audio::Output> output;
        audio::Player::Shared track;
        audio::PlaybackWorkers workers;
        mc_player_state state = MC_PLAYER_STOPPED;
        std::atomic<bool> active { true };
        mutable std::mutex mutex;
        api::Subscriptions<const mc_player_event*> subscribers;
        std::optional<decltype(subscribers)::Delivery> pending;
        bool delivering = false;
    };
} } }
