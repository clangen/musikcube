#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace musik { namespace cube {
    /* each album inserts a heading immediately before its first track.
    both indices increase together, so either can be searched in the same vector. */
    class AlbumHeaders {
    public:
        void Append(size_t track) {
            this->headers.push_back({
                .track = track,
                .row = track + this->headers.size(),
            });
        }

        size_t Count() const noexcept { return this->headers.size(); }

        bool IsHeader(size_t row) const {
            return std::ranges::binary_search(this->headers, row, {}, &Header::row);
        }

        size_t TrackForRow(size_t row) const {
            /* a heading and the track immediately below it refer to the same track.
            subtract only headings strictly above this row. */
            const auto it = std::ranges::lower_bound(this->headers, row, {}, &Header::row);
            return row - static_cast<size_t>(it - this->headers.begin());
        }

        size_t RowForTrack(size_t track) const {
            const auto it = std::ranges::upper_bound(this->headers, track, {}, &Header::track);
            return track + static_cast<size_t>(it - this->headers.begin());
        }

        std::optional<size_t> Next(size_t row) const {
            const auto it = std::ranges::upper_bound(this->headers, row, {}, &Header::row);
            if (it == this->headers.end()) {
                return std::nullopt;
            }
            return it->row;
        }

        size_t Previous(size_t row) const {
            /* the previous group shortcut also jumps to the top of an ungrouped list. */
            const auto it = std::ranges::lower_bound(this->headers, row, {}, &Header::row);
            return it == this->headers.begin() ? 0 : (it - 1)->row;
        }

    private:
        struct Header {
            size_t track;
            size_t row;
        };

        std::vector<Header> headers;
    };
} }
