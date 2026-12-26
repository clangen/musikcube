#include "track-selection.h"

std::vector<int> TrackList::SelectedRows(int anchor) const {
    if (!window || anchor < 0 || size_t(anchor) >= window->Result().Size()) {
        return {};
    }

    if (!control.GetItemState(anchor, LVIS_SELECTED)) {
        return { anchor };
    }

    std::vector<int> rows;
    rows.reserve(control.GetSelectedCount());

    for (int row = -1; (row = control.GetNextItem(row, LVNI_SELECTED)) >= 0;) {
        rows.push_back(row);
    }

    return rows;
}

PlaylistSelection PlaylistSelection::Collect(const TrackList& trackList, int anchor, std::optional<int32_t> scope) {
    PlaylistSelection selection;

    if (scope) {
        selection.commonSource = std::to_string(*scope);
    }

    // Preserve the displayed order even for sorted views and nonadjacent selections.
    for (int row : trackList.SelectedRows(anchor)) {
        if (!scope && (selection.rows.empty() || !selection.commonSource.empty())) {
            auto view = trackList.DisplayRow(row);
            auto source = view ? view->Value(MC_TRACK_FIELD_SOURCE_ID) : std::string();

            if (selection.rows.empty()) {
                selection.commonSource = source;
            }
            else if (source != selection.commonSource) {
                selection.commonSource.clear();
            }
        }

        selection.rows.push_back(trackList.SourceRow(row));
    }

    return selection;
}
