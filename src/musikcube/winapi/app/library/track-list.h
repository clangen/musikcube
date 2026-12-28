#pragma once
#include "shared/wtl-controls.h"
#include "shared/controls/list-position.h"
#include "shared/controls/list-view.h"
#include "track-sort.h"
#include <musikcore/track-list-window.hpp>

class TrackList {
public:
    struct View {
        wtl::ListPosition position;
        mc_track_search_order order = MC_TRACK_SEARCH_ALBUM;
        bool reverseOrder = false;
        int sortColumn = -1;
        int manualColumn = -1;
        bool manualDescending = false;
    };

    View SaveView(bool queue) const;
    void RestoreView(const View& view, bool queue);
    void CancelScrollRestore() { pendingPosition.reset(); }

    using SortedResult = std::function<void(std::vector<int64_t>)>;
    using ReportError = std::function<void(mc_result)>;
    void ApplySort(musik::core::api::Context&, bool manual, SortedResult, ReportError, std::function<void()>);
    size_t generation = 0;
    TrackSortRows::LibraryLabel libraryLabel;
    void ShowLibraryColumn(bool show);
    bool SelectSort(int column, bool manual);
    void ResetLibrarySort();
    void InsertColumns();
    void MeasureColumns(HFONT bold, int inset, size_t minuteDigits);
    void FitColumns(int available) { list.FitColumns(available); }
    static COLORREF RowColor(int row, bool playing, bool selected, bool unavailable);
    void Install(musik::core::api::Context&, musik::core::api::TrackList, std::function<void(mc_result)>);
    void ShowWindowRows();
    int RowCount() const;
    mc_result LoadVisible();
    std::wstring CellText(int index, int column, const std::optional<musik::core::api::Track>& row) const;
    std::vector<int> SelectedRows(int anchor) const;
    size_t SourceRow(size_t row) const;
    std::optional<musik::core::api::Track> DisplayRow(size_t row) const;
    void UpdateSortHeader(int column, bool descending) { list.SetSortIndicator(column, descending); }
    CListViewCtrl control;
    wtl::ListView list;
    std::unique_ptr<musik::core::api::TrackListWindow> window;
    mc_track_search_order order = MC_TRACK_SEARCH_ALBUM;
    bool reverseOrder = false;
    int sortColumn = -1;
    int manualColumn = -1;
    bool manualDescending = false;
    TrackSortRows sortedRows;

private:
    std::optional<wtl::ListPosition> pendingPosition;
    void ReadSortPage(musik::core::api::Context&, bool manual, size_t version, int column, bool descending,
        TrackSortRows rows, SortedResult, ReportError, std::function<void()>);
    int libraryColumnWidth = 0;
};
