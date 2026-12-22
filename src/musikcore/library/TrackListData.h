#pragma once

#include <stop_token>

#include <musikcore/abi.h>
#include <algorithm>
#include <span>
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

/* track ids are local to a library. keep the ids contiguous for the c api
and store each library at the same index so snapshots can outlive a tab. */
struct TrackListData {
    using Page = musik::core::library::query::ProjectedTrackPage;
    using LibraryPtr = std::shared_ptr<const musik::core::library::Library>;

    using DisplayPageReader = std::function<mc_result(size_t offset, size_t count, std::shared_ptr<Page> page,
        std::stop_token stop, std::function<void(mc_result)> finish)>;

    /* an empty result keeps its library for playlist writes and playback commands. */
    TrackListData(std::vector<int64_t> ids, LibraryPtr library,
        std::vector<bool> albumStarts = {}, std::map<size_t, uint64_t> albumDurations = {},
        std::vector<int64_t> playlistTrackIds = {})
    : ids(std::move(ids))
    , playlistTrackIds(std::move(playlistTrackIds))
    , albumStarts(std::move(albumStarts))
    , albumDurations(std::move(albumDurations))
    , libraries(this->ids.empty() && library ? 1 : this->ids.size(), library) {}

    TrackListData(std::vector<int64_t> ids, std::vector<LibraryPtr> libraries)
    : ids(std::move(ids))
    , libraries(std::move(libraries))
    , multipleHandles(std::adjacent_find(this->libraries.begin(), this->libraries.end(),
          std::not_equal_to<>()) != this->libraries.end()) {
        if (this->libraries.size() != this->ids.size()) {
            throw std::invalid_argument("each track needs a library slot");
        }
    }

    TrackListData(size_t count, DisplayPageReader reader)
    : readDisplayPage(std::move(reader)), displayCount(count) {
        if (!this->readDisplayPage) {
            throw std::invalid_argument("display-only track list requires a page reader");
        }
    }

    size_t Size() const noexcept { return this->readDisplayPage ? this->displayCount : this->ids.size(); }

    LibraryPtr LibraryAt(size_t index) const noexcept {
        return index < this->ids.size() ? this->libraries[index] : nullptr;
    }

    /* bulk checks see one handle if all rows share it, otherwise every slot.
    use `LibraryAt()` for row lookups, including bounds checks on empty results. */
    std::span<const LibraryPtr> Libraries() const noexcept {
        if (!this->multipleHandles && !this->libraries.empty()) {
            return { this->libraries.data(), 1 };
        }
        return this->libraries;
    }

    /* two handles can share a library's ids. an unresolved row or a row
    from another library makes it unsafe to send all ids to one library. */
    bool IsMixedLibrary() const;
    bool BelongsTo(const musik::core::library::Library& library) const;
    LibraryPtr CacheLibraryAt(size_t index) const;
    std::shared_ptr<const TrackListData> CopyRows(std::span<const size_t> indices) const;

    const std::vector<int64_t> ids;
    const std::vector<int64_t> playlistTrackIds;
    const std::vector<bool> albumStarts;
    const std::map<size_t, uint64_t> albumDurations;
    const DisplayPageReader readDisplayPage;

private:
    /* restored rows have a null slot until their library connects. */
    const std::vector<LibraryPtr> libraries;
    /* cache this check so reading a single page never scans the full list. */
    const bool multipleHandles = false;
    const size_t displayCount = 0;
};
