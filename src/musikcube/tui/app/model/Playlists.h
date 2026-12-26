#pragma once

#include <app/util/Locale.h>
#include <musikcore/library.hpp>
#include <algorithm>
#include <vector>

namespace musik { namespace cube {
    inline void GroupPlaylists(std::vector<core::api::PlaylistEntry>& entries) {
        /* keep the name and ID order from `ListPlaylists()` within each group. */
        std::stable_partition(entries.begin(), entries.end(), [](const auto& entry) {
            return entry.kind == MC_PLAYLIST_SMART;
        });
    }

    inline std::string PlaylistOwnerLabel(const core::api::PlaylistEntry& entry) {
        if (!entry.sourceId) {
            return _TSTR("smart_global");
        }
        return *entry.sourceId == 0
            ? _TSTR("smart_files")
            : _TSTR("smart_source") + " " + std::to_string(*entry.sourceId);
    }

    inline std::string PlaylistRowLabel(const std::vector<core::api::PlaylistEntry>& entries, size_t index) {
        const auto& entry = entries[index];
        std::string label = entry.kind == MC_PLAYLIST_SMART ? "* " : "";
        /* equal names are adjacent within each kind. put the ID before any clipped text. */
        if ((index && entries[index - 1].name == entry.name) ||
            (index + 1 < entries.size() && entries[index + 1].name == entry.name))
        {
            label += "#" + std::to_string(entry.id) + " " + PlaylistOwnerLabel(entry) + " · ";
        }
        return label + entry.name;
    }
} }
