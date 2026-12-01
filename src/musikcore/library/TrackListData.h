#pragma once

#include <musikcore/abi.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <utility>
#include <stdexcept>

namespace musik { namespace core { namespace library {
    class Library;
    namespace query {
        struct ProjectedTrackPage;
    }
} } }

/* immutable entries shared by SDK track lists and playback queue snapshots. */
struct TrackListData {
    using DisplayPageReader = std::function<mc_result(size_t, size_t, const std::vector<std::string>&,
        const std::atomic_bool&, musik::core::library::query::ProjectedTrackPage&)>;

    TrackListData(std::vector<int64_t> ids, std::shared_ptr<const musik::core::library::Library> origin,
        std::vector<bool> albumStarts = {}, std::map<size_t, uint64_t> albumDurations = {},
        std::vector<int64_t> playlistTrackIds = {})
    : ids(std::move(ids))
    , playlistTrackIds(std::move(playlistTrackIds))
    , albumStarts(std::move(albumStarts))
    , albumDurations(std::move(albumDurations))
    , library(std::move(origin)) {}

    TrackListData(size_t count, DisplayPageReader reader)
    : readDisplayPage(std::move(reader)), displayCount(count) {
        if (!this->readDisplayPage) {
            throw std::invalid_argument("display-only track list requires a page reader");
        }
    }

    size_t Size() const noexcept { return this->readDisplayPage ? this->displayCount : this->ids.size(); }

    const std::vector<int64_t> ids;
    const std::vector<int64_t> playlistTrackIds;
    const std::vector<bool> albumStarts;
    const std::map<size_t, uint64_t> albumDurations;
    const std::shared_ptr<const musik::core::library::Library> library;
    const DisplayPageReader readDisplayPage;

private:
    const size_t displayCount = 0;
};
