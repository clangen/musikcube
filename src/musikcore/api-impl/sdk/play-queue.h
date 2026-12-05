#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/playback.h>
#include <memory>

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
