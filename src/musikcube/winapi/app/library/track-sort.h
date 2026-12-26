#pragma once
#include <musikcore/library.hpp>
#include <functional>
#include <string>
#include <vector>

class TrackSortRows {
public:
    static constexpr int TitleColumn = 1;
    static constexpr int TimeColumn = 5;
    static constexpr int RatingColumn = 6;
    static constexpr int LibraryColumn = 7;
    using LibraryLabel = std::function<std::wstring(size_t)>;
    void Append(const musik::core::api::TrackPage& page, int column, const LibraryLabel& libraryLabel);
    void Sort(int column, bool descending);
    std::vector<int64_t> TrackIds() const;
    size_t Size() const { return rows.size(); }
    size_t SourceRow(size_t displayRow) const;
    std::optional<musik::core::api::Track> Track(size_t displayRow) const;

private:
    struct Row {
        // Queue and playlist commands address the original occurrence, even for duplicate IDs.
        size_t source;
        musik::core::api::Track track;
        std::wstring text;
        int64_t number;
        std::chrono::duration<double> duration { -1 };
    };

    std::vector<Row> rows;
};
