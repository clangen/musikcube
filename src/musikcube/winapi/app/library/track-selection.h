#pragma once
#include "track-list.h"
#include <musikcore/musikcore.hpp>

struct PlaylistSelection {
    std::vector<size_t> rows;
    std::string commonSource;
    bool compatible = true;

    static PlaylistSelection Collect(const TrackList& trackList, int anchor, std::optional<int32_t> source);

    bool Accepts(const musik::core::api::PlaylistEntry& target) const {
        return target.kind == MC_PLAYLIST_MANUAL && compatible && !rows.empty() &&
            (!target.sourceId || commonSource == std::to_string(*target.sourceId));
    }
};
