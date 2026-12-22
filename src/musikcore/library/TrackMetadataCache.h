#pragma once

#include "query/TrackReadQueries.h"

#include <algorithm>
#include <list>
#include <mutex>
#include <unordered_map>

namespace musik { namespace core { namespace library {
    /* retain recently read metadata across reordered results from one library handle.
    this is display data, not a replacement for reading current values from the library. */
    class TrackMetadataCache final {
    public:
        void Store(const query::ProjectedTrackPage& page) {
            std::lock_guard lock(this->mutex);
            for (const auto& row : page.rows) {
                const auto found = this->index.find(row.id);
                auto merged = found == this->index.end() ? query::ProjectedTrackPage {} : *found->second;
                if (merged.rows.empty()) {
                    merged.rows.push_back({ row.id, {}, {} });
                    merged.total = 1;
                }
                auto& values = merged.rows.front();
                for (size_t field = 0; field < page.names.size(); ++field) {
                    const auto name = std::find(merged.names.begin(), merged.names.end(), page.names[field]);
                    if (name == merged.names.end()) {
                        merged.names.push_back(page.names[field]);
                        values.fields.push_back(row.fields[field]);
                    }
                    else {
                        values.fields[name - merged.names.begin()] = row.fields[field];
                    }
                }
                values.replayGain = row.replayGain;
                size_t bytes = 0;
                for (const auto& name : merged.names) {
                    bytes += name.size();
                }
                for (const auto& field : values.fields) {
                    for (const auto& value : field) {
                        bytes += value.size() + sizeof(std::string);
                    }
                }
                /* unusually large metadata remains readable, but must not grow the display cache. */
                if (bytes > MaxTrackBytes || merged.names.size() > MaxFields) {
                    if (found != this->index.end()) {
                        this->pages.erase(found->second);
                        this->index.erase(found);
                    }
                    continue;
                }
                if (found != this->index.end()) {
                    *found->second = std::move(merged);
                    this->pages.splice(this->pages.end(), this->pages, found->second);
                }
                else {
                    this->pages.push_back(std::move(merged));
                    try {
                        this->index.emplace(row.id, std::prev(this->pages.end()));
                    }
                    catch (...) {
                        this->pages.pop_back();
                        throw;
                    }
                    if (this->index.size() > MaxTracks) {
                        this->index.erase(this->pages.front().rows.front().id);
                        this->pages.pop_front();
                    }
                }
            }
        }

        bool Read(int64_t id, const std::vector<std::string>& fields, query::ProjectedTrackPage& output) const {
            std::lock_guard lock(this->mutex);
            const auto found = this->index.find(id);
            if (found == this->index.end()) {
                return false;
            }
            const auto& page = *found->second;
            query::ProjectedTrackPage result;
            result.names = fields;
            result.total = 1;
            result.rows.push_back({ id, {}, page.rows.front().replayGain });
            for (const auto& field : fields) {
                const auto name = std::find(page.names.begin(), page.names.end(), field);
                if (name == page.names.end()) {
                    return false;
                }
                result.rows.front().fields.push_back(page.rows.front().fields[name - page.names.begin()]);
            }
            output = std::move(result);
            return true;
        }

    private:
        static constexpr size_t MaxTracks = 1024;
        static constexpr size_t MaxTrackBytes = 16 * 1024;
        static constexpr size_t MaxFields = 64;

        mutable std::mutex mutex;
        std::list<query::ProjectedTrackPage> pages;
        std::unordered_map<int64_t, decltype(pages)::iterator> index;
    };
} } }
