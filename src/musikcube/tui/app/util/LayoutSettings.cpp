#include "LayoutSettings.h"
#include "../../../shared/RemoteLibrarySettings.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <charconv>
#include <utility>

namespace api = musik::core::api;
using namespace musik::cube;
using Json = nlohmann::ordered_json;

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

    Json readLayouts(const RemoteLibrarySettings& libraries, int32_t id) {
        const auto found = libraries.layouts.find(id);
        return found == libraries.layouts.end() ? Json::object() : Json::parse(found->second);
    }
}

LayoutSettings::LayoutSettings(std::shared_ptr<RemoteLibrarySettings> libraries, int32_t id, std::string uuid)
: libraries(std::move(libraries))
, id(id)
, uuid(std::move(uuid)) {
    Json values;
    if (this->id == LocalLibrary) {
        this->local.emplace(("tui-session-0-" + this->uuid).c_str());
    }
    else {
        values = readLayouts(*this->libraries, this->id).value(this->uuid, Json::object());
    }

    const auto text = [&](const char* key) {
        if (this->local) {
            return this->local->GetString(key);
        }
        const auto value = values.find(key);
        return value != values.end() && value->is_string() ? value->get<std::string>() : std::string {};
    };
    const auto matchType = [&](const char* key) {
        const bool isRegex = this->local
            ? this->local->GetInt(key) == regex
            : values[key].is_number_integer() && values[key] == regex;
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
    if (this->local) {
        this->browse.filterVisible = this->local->GetBool(browseFilterVisible);
        /* the local settings store only supports 32-bit integers and doubles. */
        const auto value = this->local->GetString(browseCategoryId);
        const auto end = value.data() + value.size();
        int64_t parsed = 0;
        const auto result = std::from_chars(value.data(), end, parsed);
        if (result.ec == std::errc {} && result.ptr == end) {
            this->browse.categoryId = parsed;
        }
    }
    else {
        this->browse.filterVisible = values[browseFilterVisible] == true;
        const auto& value = values[browseCategoryId];
        if (value.is_number_integer() && (!value.is_number_unsigned() || value.get<uint64_t>() <= INT64_MAX)) {
            this->browse.categoryId = value.get<int64_t>();
        }
    }
    this->categorySearch.filter = text(categoryFilter);
    this->categorySearch.matchType = matchType(categoryMatchType);
    this->trackSearch.filter = text(trackFilter);
    this->trackSearch.matchType = matchType(trackMatchType);
}

mc_result LayoutSettings::Save() {
    Json layouts;
    if (!this->local) {
        const auto& profiles = this->libraries->profiles;
        if (std::ranges::find(profiles, this->id, &SavedRemoteLibrary::id) == profiles.end()) {
            /* removing the selected profile also closes its layout. */
            return MC_OK;
        }
        layouts = readLayouts(*this->libraries, this->id);
    }

    std::vector<mc_setting_entry> entries;
    const auto write = [&](const char* key, const auto& value) {
        if (this->local) {
            entries.push_back(api::Setting(key, value));
        }
        else {
            layouts[this->uuid][key] = value;
        }
    };
    for (const auto& [view, label] : views) {
        if (this->view == view) {
            write(libraryView, label);
            break;
        }
    }
    write(browseDirectoryRoot, this->directoryRoot);
    write(browseCategoryType, this->browse.categoryType);
    write(browseFilterVisible, this->browse.filterVisible);
    write(browseFilter, this->browse.filter);
    write(categoryFilter, this->categorySearch.filter);
    write(categoryMatchType, this->categorySearch.matchType == MC_TRACK_SEARCH_REGEX ? regex : substring);
    write(trackFilter, this->trackSearch.filter);
    write(trackMatchType, this->trackSearch.matchType == MC_TRACK_SEARCH_REGEX ? regex : substring);

    if (this->local) {
        const auto categoryId = std::to_string(this->browse.categoryId);
        entries.push_back(api::Setting(browseCategoryId, categoryId));
        this->local->Write(entries);
        return this->local->Save();
    }
    layouts[this->uuid][browseCategoryId] = this->browse.categoryId;
    auto& text = this->libraries->layouts[this->id];
    auto updated = layouts.dump();
    if (updated == text) {
        return MC_OK;
    }
    text.swap(updated);
    const auto result = this->libraries->Save("tui");
    if (result != MC_OK) {
        text.swap(updated);
    }
    return result;
}
