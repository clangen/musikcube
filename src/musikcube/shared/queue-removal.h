#pragma once

#include <musikcore/musikcore.hpp>
#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

// Each Remove consumes one queue revision. Local edits publish the next
// snapshot immediately. A server sends it in a later queue notification.
class QueueRemoval {
public:
    bool Pending() const { return !remaining.empty() && std::chrono::steady_clock::now() < deadline; }

    mc_result Start(musik::core::api::Playback& playback, const musik::core::api::PlayQueue& displayed,
        std::vector<size_t> positions) {
        if (Pending()) {
            return MC_ERROR_BUSY;
        }
        auto current = playback.Queue();
        if (!current || !displayed.SameEntries(*current)) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        // Remove higher positions first so lower positions keep their meaning.
        std::sort(positions.begin(), positions.end());
        if (positions.empty() || positions.back() >= current->Size() ||
            std::adjacent_find(positions.begin(), positions.end()) != positions.end())
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (positions.size() == current->Size() && playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL) {
            return playback.ClearQueue();
        }
        remaining = std::move(positions);
        return Remove(playback, std::move(*current));
    }

    mc_result Continue(musik::core::api::Playback& playback) {
        if (!Pending()) {
            return MC_OK;
        }
        auto current = playback.Queue();
        if (current && current->SameEntries(*before)) {
            return MC_OK;
        }
        if (!current || !MatchesRemoval(*before, *current, lastRemoved)) {
            *this = {};
            return MC_ERROR_STALE_SNAPSHOT;
        }
        return Remove(playback, std::move(*current));
    }

private:
    static bool MatchesRemoval(
        const musik::core::api::PlayQueue& previous, const musik::core::api::PlayQueue& current, size_t removed) {
        if (current.Size() + 1 != previous.Size()) {
            return false;
        }
        // Another controller may have edited the queue while our command
        // was in flight. Check the surviving IDs when the server exposes them.
        size_t count = 0;
        const auto* oldIds = previous.Ids(count);
        const auto* newIds = current.Ids(count);
        if (!oldIds || !newIds) {
            return !oldIds && !newIds;
        }
        return std::equal(oldIds, oldIds + removed, newIds) &&
            std::equal(oldIds + removed + 1, oldIds + previous.Size(), newIds + removed);
    }

    mc_result Remove(musik::core::api::Playback& playback, musik::core::api::PlayQueue current) {
        while (!remaining.empty()) {
            lastRemoved = remaining.back();
            const auto status = playback.Remove(current, lastRemoved);
            remaining.pop_back();
            if (status != MC_OK || remaining.empty()) {
                *this = {};
                return status;
            }
            auto updated = playback.Queue();
            if (updated && updated->SameEntries(current)) {
                before = std::move(current);
                deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                return MC_OK;
            }
            if (!updated || updated->Size() + 1 != current.Size()) {
                *this = {};
                return MC_ERROR_STALE_SNAPSHOT;
            }
            current = std::move(*updated);
        }
        return MC_OK;
    }

    std::vector<size_t> remaining;
    size_t lastRemoved = 0;
    std::optional<musik::core::api::PlayQueue> before;
    std::chrono::steady_clock::time_point deadline;
};
