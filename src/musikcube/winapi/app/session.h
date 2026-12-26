#pragma once
#include "shared/controls/activity-log.h"
#include <musikcore/musikcore.hpp>
#include <memory>

// One local context spans library switches. Its listeners and the callback
// target must outlive any work queued by playback or the indexer.
class PlayerSession {
public:
    void Open(HWND window, UINT wakeMessage);
    void Close();

    wtl::ActivityLog activityLog;
    std::unique_ptr<musik::core::api::Context> musikcore;
    std::unique_ptr<musik::core::api::Playback> playback;
    std::unique_ptr<musik::core::api::Indexer> indexer;
    musik::core::api::Listener playbackListener;
    musik::core::api::Listener queueListener;
    musik::core::api::Listener indexerListener;
    musik::core::api::Listener playlistListener;

private:
    HWND window = nullptr;
    UINT wakeMessage = 0;
};
