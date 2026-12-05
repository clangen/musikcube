#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/audio/PlaybackWorkers.h>
#include <musikcore/message.hpp>
#include <musikcore/player.h>

namespace musik { namespace core { namespace ffi {
    enum class PlayerCommand { Pause, Resume, Stop, Seek, Volume };

    /* one independently controlled URI and its playback workers. */
    class UriPlayer final : public runtime::IMessageTarget, private audio::Player::EventListener {
    public:
        /* a queue-less session exposes state through snapshots only. */
        explicit UriPlayer(std::shared_ptr<runtime::IMessageQueue> queue = {});
        ~UriPlayer() override;
        mc_result Close();
        void Shutdown();
        mc_result Play(mc_string_view view);
        mc_result Control(PlayerCommand command, double value);
        mc_result Snapshot(mc_player_snapshot& result) const;
        mc_result SetCallback(mc_player_changed_fn callback, void* data);
        UriPlayer(const UriPlayer&) = delete;
        UriPlayer& operator=(const UriPlayer&) = delete;

    private:
        static constexpr int Changed = 1;
        mc_result Check() const;
        void ProcessMessage(runtime::IMessage& message) override;
        void StopTrack();
        void OnPlayerBuffered(audio::Player* sender) override;
        void OnPlayerStarted(audio::Player* sender) override;
        void OnPlayerFinished(audio::Player* sender) override;
        void OnPlayerOpenFailed(audio::Player* sender) override;
        void Finish(audio::Player* sender, mc_player_state terminal);
        void Notify();

        const std::shared_ptr<runtime::IMessageQueue> queue;
        const std::thread::id owner;
        std::shared_ptr<audio::Output> output;
        audio::Player::Shared track;
        audio::PlaybackWorkers workers;
        mc_player_state state = MC_PLAYER_STOPPED;
        std::atomic<bool> active { true };
        mutable std::mutex mutex;
        /* replacing the observer invalidates callbacks already queued for delivery. */
        StateVersion callbackVersion = {};
        bool pending = false;
        mc_player_changed_fn callback = nullptr;
        void* data = nullptr;
        bool delivering = false;
    };
} } }
