#pragma once

#include <musikcore/playback.h>

struct TrackListData;

namespace musik { namespace core { namespace audio {
    /* operations common to playback on this machine and playback on a server.
    the SDK validates caller arguments before invoking the selected target. */
    class IPlaybackService {
    public:
        virtual ~IPlaybackService() = default;

        /* Discard pending work when another playback destination takes over.
           The host can select the local service again later. */
        virtual void Retire() = 0;

        virtual mc_playback_status GetStatus() const = 0;
        virtual mc_result GetState(mc_playback_state& playbackState) = 0;
        virtual mc_result CurrentTrack(mc_track_ref& track) = 0;
        virtual mc_result CurrentMetadata(mc_track_page& page) = 0;
        virtual mc_result GetQueueSnapshot(mc_play_queue& queue) = 0;
        virtual mc_result Control(mc_playback_command command) = 0;
        virtual mc_result SetVolume(double volume) = 0;
        virtual mc_result SetPosition(double seconds) = 0;
        virtual mc_result Play(const TrackListData& tracks, size_t index) = 0;
        virtual mc_result Insert(const TrackListData& tracks, mc_playback_track_action placement) = 0;
        virtual mc_result ReplaceQueue(const TrackListData& tracks) = 0;
        virtual mc_result HotSwapQueue(const TrackListData& tracks, size_t index) = 0;
        virtual mc_result PlayQueueEntry(const mc_play_queue& queue, size_t index) = 0;
        virtual mc_result MoveQueueEntry(const mc_play_queue& queue, size_t from, size_t to) = 0;
        virtual mc_result RemoveQueueEntry(const mc_play_queue& queue, size_t index) = 0;
        virtual mc_result ClearQueue() = 0;
    };

} } }
