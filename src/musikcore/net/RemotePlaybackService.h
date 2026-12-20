#pragma once

#include <stop_token>

#include <musikcore/detail/state-version.hpp>
#include <musikcore/api-impl/sdk/play-queue.h>
#include <musikcore/audio/IPlaybackService.h>
#include <atomic>
#include <condition_variable>
#include <map>
#include <nlohmann/json.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace musik { namespace core { namespace library {
    class RemoteLibraryService;
    namespace query {
        struct ProjectedTrackPage;
    }
} } }

namespace musik { namespace core { namespace net {
    class WebSocketClient;

    /* mirrors a single remote player. snapshots are updated only by the server;
    commands never wait for a reply or advance the local mirror optimistically. */
    class RemotePlaybackService final : public audio::IPlaybackService, public std::enable_shared_from_this<RemotePlaybackService> {
    public:
        using Clock = std::chrono::steady_clock;
        using TimeSource = Clock::time_point (*)();

        static std::shared_ptr<RemotePlaybackService> Open(
            const std::shared_ptr<library::RemoteLibraryService>& service,
            std::function<void(mc_playback_event_type)> changed, std::function<void()> queueChanged,
            TimeSource now = Clock::now);

        void Retire() override;
        static bool IsPlaybackMessage(const nlohmann::json& message);

        void Update(WebSocketClient& client, const nlohmann::json* message);

        mc_playback_status GetStatus() const override;
        mc_result GetState(mc_playback_state& playbackState) override;
        mc_result CurrentTrack(mc_track_ref& track) override;
        mc_result CurrentMetadata(mc_track_page& page) override;
        mc_result GetQueueSnapshot(mc_play_queue& queue) override;
        mc_result Control(mc_playback_command command) override;
        mc_result SetVolume(double volume) override;
        mc_result SetPosition(double seconds) override;
        mc_result Play(const TrackListData& tracks, size_t index) override;
        mc_result Insert(const TrackListData& tracks, mc_playback_track_action placement) override;
        mc_result ReplaceQueue(const TrackListData& tracks) override;
        mc_result HotSwapQueue(const TrackListData& tracks, size_t index) override;
        mc_result PlayQueueEntry(const mc_play_queue& queue, size_t index) override;
        mc_result MoveQueueEntry(const mc_play_queue& queue, size_t from, size_t to) override;
        mc_result RemoveQueueEntry(const mc_play_queue& queue, size_t index) override;
        mc_result ClearQueue() override;

    private:
        struct PendingQueue {
            std::vector<int64_t> ids;
            size_t count = 0;
            int64_t current = -1;
            int64_t retained = -1;
            bool shuffled = false;
            bool localLibrary = false;
            StateVersion queueVersion = {};
        };

        RemotePlaybackService(const std::shared_ptr<library::RemoteLibraryService>& service,
            std::function<void(mc_playback_event_type)> changed, std::function<void()> queueChanged, TimeSource now);
        bool AcceptOverview(WebSocketClient& client, const nlohmann::json& data,
            std::vector<mc_playback_event_type>& events, bool& queueChanged);
        bool AcceptPage(WebSocketClient& client, const nlohmann::json& data);
        void Refresh(WebSocketClient& client);
        bool ContinueQueueRead(WebSocketClient& client);
        bool UpdateQueuePosition();
        mc_result SendTracks(const char* name, const TrackListData& tracks, nlohmann::json options);
        mc_result SendQueueEdit(const char* action, const mc_play_queue& snapshot, size_t from, size_t to);
        struct MetadataRead;
        mc_result ReadQueueMetadata(const std::shared_ptr<MetadataRead>& read, const nlohmann::json* reply = nullptr);
        mc_result Send(const char* name, nlohmann::json options, StateVersion expectedConnectionVersion, StateVersion queueVersion = {},
            std::optional<std::vector<int64_t>> trackIds = std::nullopt);

        const std::weak_ptr<library::RemoteLibraryService> service;
        const std::function<void(mc_playback_event_type)> changed;
        const std::function<void()> queueChanged;
        const TimeSource readClock;
        mutable std::mutex mutex;
        std::map<std::string, std::shared_ptr<MetadataRead>> metadataReads;
        StateVersion connectionVersion = {};
        mc_result status = MC_ERROR_BUSY;
        mc_playback_state playbackState = MC_PLAYBACK_STATE_DEFAULT;
        nlohmann::json track;
        Clock::time_point received, overviewSent, pageSent;
        std::string overviewId, pageId;
        bool refreshAfterReply = false;
        PendingQueue pending;
        mc_play_queue queue;
    };
} } }
