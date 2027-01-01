#include "LayoutSettings.h"
#include <shared/LibrarySettings.h>
#include <shared/LibrarySessionLayouts.h>

#include <algorithm>
#include <utility>

using namespace musik::cube;
using Json = layouts::Json;

namespace {
    using View = LayoutSettings::View;
    constexpr std::pair<View, const char*> views[] = {
        { View::Browse, "Browse" },
        { View::Directory, "Directory" },
        { View::CategorySearch, "CategoryFilter" },
        { View::TrackSearch, "TrackFilter" },
        { View::NowPlaying, "NowPlaying" },
    };

    constexpr auto libraryView = "LastLibraryView";
    constexpr auto browseCategoryType = "LastBrowseCategoryType";
    constexpr auto browseCategoryId = "LastBrowseCategoryId";
    constexpr auto browseFilterVisible = "LastBrowseFilterVisible";
    constexpr auto browseFilter = "LastBrowseFilter";
    constexpr auto browseDirectoryRoot = "LastBrowseDirectoryRoot";
    constexpr auto categoryFilter = "LastCategoryFilter";
    constexpr auto categoryMatchType = "LastCategoryFilterMatchType";
    constexpr auto trackFilter = "LastTrackFilter";
    constexpr auto trackMatchType = "LastTrackFilterMatchType";

    /* the stored values predate mc_track_search_mode. */
    constexpr int substring = 1;
    constexpr int regex = 2;
}

LayoutSettings::LayoutSettings(std::shared_ptr<LibrarySettings> libraries, int32_t id, std::string uuid)
: libraries(std::move(libraries))
, id(id)
, uuid(std::move(uuid)) {
    auto values = layouts::Read("tui", this->id, this->uuid);
    const auto text = [&](const char* key) {
        const auto value = values.find(key);
        return value != values.end() && value->is_string() ? value->get<std::string>() : std::string {};
    };
    const auto matchType = [&](const char* key) {
        const bool isRegex = values[key].is_number_integer() && values[key] == regex;
        return isRegex ? MC_TRACK_SEARCH_REGEX : MC_TRACK_SEARCH_SUBSTRING;
    };

    const auto name = text(libraryView);
    for (const auto& [view, label] : views) {
        if (name == label) {
            this->view = view;
            break;
        }
    }
    this->directoryRoot = text(browseDirectoryRoot);
    this->browse.categoryType = text(browseCategoryType);
    this->browse.filter = text(browseFilter);
    this->browse.filterVisible = values[browseFilterVisible] == true;
    const auto& value = values[browseCategoryId];
    if (value.is_number_integer() && (!value.is_number_unsigned() || value.get<uint64_t>() <= INT64_MAX)) {
        this->browse.categoryId = value.get<int64_t>();
    }
    this->categorySearch.filter = text(categoryFilter);
    this->categorySearch.matchType = matchType(categoryMatchType);
    this->trackSearch.filter = text(trackFilter);
    this->trackSearch.matchType = matchType(trackMatchType);
}

mc_result LayoutSettings::Save() const {
    /* removing the selected library also closes its layout. */
    if (this->id != DefaultLocalLibrary && !this->libraries->IsLocal(this->id)) {
        const auto& remotes = this->libraries->remotes;
        if (std::ranges::find(remotes, this->id, &SavedRemoteLibrary::id) == remotes.end()) {
            return MC_OK;
        }
    }
    Json values {
        { browseDirectoryRoot, this->directoryRoot },
        { browseCategoryType, this->browse.categoryType },
        { browseCategoryId, this->browse.categoryId },
        { browseFilterVisible, this->browse.filterVisible },
        { browseFilter, this->browse.filter },
        { categoryFilter, this->categorySearch.filter },
        { categoryMatchType, this->categorySearch.matchType == MC_TRACK_SEARCH_REGEX ? regex : substring },
        { trackFilter, this->trackSearch.filter },
        { trackMatchType, this->trackSearch.matchType == MC_TRACK_SEARCH_REGEX ? regex : substring },
    };
    for (const auto& [view, label] : views) {
        if (this->view == view) {
            values[libraryView] = label;
            break;
        }
    }
    return layouts::Save("tui", this->id, this->uuid, std::move(values));
}

mc_result LayoutSettings::Remove(int32_t id) {
    return layouts::Remove(id);
}
