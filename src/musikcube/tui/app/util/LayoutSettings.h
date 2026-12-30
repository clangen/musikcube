#pragma once

#include <musikcore/library.h>
#include <musikcore/settings.hpp>
#include <memory>
#include <optional>
#include <string>

namespace musik { namespace cube {
    struct RemoteLibrarySettings;

    struct LayoutSettings {
        enum class View { Browse, Directory, CategorySearch, TrackSearch, NowPlaying };

        struct Browse {
            std::string categoryType;
            int64_t categoryId = -1;
            bool filterVisible = false;
            std::string filter;
        };

        struct Search {
            std::string filter;
            mc_track_search_mode matchType = MC_TRACK_SEARCH_SUBSTRING;
        };

        LayoutSettings(std::shared_ptr<RemoteLibrarySettings> libraries, int32_t id, std::string uuid);

        mc_result Save();

        View view = View::Browse;
        Browse browse;
        Search categorySearch;
        Search trackSearch;
        std::string directoryRoot;

    private:
        /* a tab can close after the active library changes. save to the original database. */
        std::optional<core::api::Settings> local;
        std::shared_ptr<RemoteLibrarySettings> libraries;
        int32_t id;
        std::string uuid;
    };
} }
