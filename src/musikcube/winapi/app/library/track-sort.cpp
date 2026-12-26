#include "track-sort.h"
#include "shared/text/encoding.h"
#include <shlwapi.h>
#include <algorithm>

void TrackSortRows::Append(const musik::core::api::TrackPage& page, int column, const LibraryLabel& libraryLabel) {
    for (size_t i = 0; i < page.Size(); ++i) {
        auto track = page.Track(i);
        Row row { rows.size(), track, {}, -1 };

        switch (column) {
            case 0:
                row.number = track.TrackNumber().value_or(-1);
                break;
            case TitleColumn:
                row.text = wtl::Wide(track.Title());
                break;
            case 2:
                row.text = wtl::Wide(track.Artist());
                break;
            case 3:
                row.text = wtl::Wide(track.Album());
                break;
            case 4:
                row.text = wtl::Wide(track.Genre());
                break;
            case TimeColumn:
                if (auto time = track.Duration()) {
                    row.duration = *time;
                }
                break;
            case RatingColumn:
                row.number = track.Rating().value_or(-1);
                break;
            case LibraryColumn:
                row.text = libraryLabel(row.source);
                break;
        }

        rows.push_back(std::move(row));
    }
}

void TrackSortRows::Sort(int column, bool descending) {
    std::stable_sort(rows.begin(), rows.end(), [=](const Row& a, const Row& b) {
        if ((column >= TitleColumn && column <= 4) || column == LibraryColumn) {
            int comparison = StrCmpLogicalW(a.text.c_str(), b.text.c_str());

            return descending ? comparison > 0 : comparison < 0;
        }

        if (column == TimeColumn) {
            return descending ? a.duration > b.duration : a.duration < b.duration;
        }

        return descending ? a.number > b.number : a.number < b.number;
    });
}

std::vector<int64_t> TrackSortRows::TrackIds() const {
    std::vector<int64_t> ids;
    ids.reserve(rows.size());

    for (const auto& row : rows) {
        ids.push_back(row.track.Id());
    }

    return ids;
}

size_t TrackSortRows::SourceRow(size_t displayRow) const {
    return displayRow < rows.size() ? rows[displayRow].source : displayRow;
}

std::optional<musik::core::api::Track> TrackSortRows::Track(size_t displayRow) const {
    if (displayRow < rows.size()) {
        return rows[displayRow].track;
    }

    return std::nullopt;
}
