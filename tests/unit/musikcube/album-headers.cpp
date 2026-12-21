#include <app/window/AlbumHeaders.h>

#include <cstdio>

using namespace musik::cube;

int main() {
    AlbumHeaders headers;
    if (headers.Count() || headers.IsHeader(0) || headers.TrackForRow(4) != 4 || headers.RowForTrack(4) != 4 ||
        headers.Next(0) || headers.Previous(4) != 0)
    {
        std::fprintf(stderr, "Ungrouped tracks must keep their original positions\n");
        return 1;
    }

    /* three albums, with a single track in the middle album. */
    headers.Append(0);
    headers.Append(2);
    headers.Append(3);
    constexpr size_t trackRows[] = { 1, 2, 4, 6, 7 };
    constexpr size_t rowTracks[] = { 0, 0, 1, 2, 2, 3, 3, 4 };
    for (size_t track = 0; track < std::size(trackRows); ++track) {
        if (headers.RowForTrack(track) != trackRows[track] || headers.IsHeader(trackRows[track])) {
            std::fprintf(stderr, "Wrong display row for track %zu\n", track);
            return 1;
        }
    }
    for (size_t row = 0; row < std::size(rowTracks); ++row) {
        if (headers.TrackForRow(row) != rowTracks[row]) {
            std::fprintf(stderr, "Wrong track for display row %zu\n", row);
            return 1;
        }
    }
    if (headers.Count() != 3 || !headers.IsHeader(0) || !headers.IsHeader(3) || !headers.IsHeader(5) ||
        headers.Next(0) != 3 || headers.Next(2) != 3 || headers.Next(3) != 5 || headers.Next(5) ||
        headers.Previous(0) != 0 || headers.Previous(4) != 3 || headers.Previous(5) != 3 || headers.Previous(7) != 5)
    {
        std::fprintf(stderr, "Album navigation skipped a heading or crossed the ends of the list\n");
        return 1;
    }
    return 0;
}
