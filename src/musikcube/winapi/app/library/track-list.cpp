#include "track-list.h"
#include "shared/layout/measure.h"
#include "shared/controls/dialog-input.h"
#include "shared/theme/theme.h"
#include "shared/text/encoding.h"
#include "app/settings/localization.h"
#include <algorithm>
#include "queue-selection.h"

namespace api = musik::core::api;

namespace {
    constexpr size_t SortPageSize = 512;

    struct Column {
        const wchar_t* labelKey;
        int width;
        mc_track_search_order order;
    };

    constexpr Column columns[] = { { L"track_number_column", 6, MC_TRACK_SEARCH_ALBUM },
        { L"title", 30, MC_TRACK_SEARCH_TITLE }, { L"artist", 19, MC_TRACK_SEARCH_ARTIST },
        { L"album", 19, MC_TRACK_SEARCH_ALBUM }, { L"genre", 10, MC_TRACK_SEARCH_GENRE },
        { L"time", 7, MC_TRACK_SEARCH_DURATION }, { L"rating", 9, MC_TRACK_SEARCH_RATING_ASC } };
}

TrackList::View TrackList::SaveView(bool queue) const {
    if (queue) {
        return { {}, order, reverseOrder, sortColumn };
    }

    // The result can still be in flight when the user switches tabs again.
    const auto position = pendingPosition ? *pendingPosition : wtl::ListPosition::Capture(control);
    return { position, order, reverseOrder, sortColumn, manualColumn, manualDescending };
}

void TrackList::RestoreView(const View& view, bool queue) {
    order = view.order;
    reverseOrder = view.reverseOrder;
    sortColumn = view.sortColumn;
    // The displayed queue keeps its own sort and scroll position across tabs.
    if (!queue) {
        manualColumn = view.manualColumn;
        manualDescending = view.manualDescending;
        pendingPosition = view.position;
    }
}

void TrackList::InsertColumns() {
    static_assert(std::size(columns) == TrackSortRows::LibraryColumn);
    for (int i = 0; i < std::size(columns); ++i) {
        const auto align = i == TrackSortRows::TimeColumn ? LVCFMT_RIGHT : LVCFMT_LEFT;
        control.InsertColumn(i, Localize(columns[i].labelKey).c_str(), align, columns[i].width);
    }

    list.Attach(control);
}

void TrackList::MeasureColumns(HFONT bold, int inset, size_t minuteDigits) {
    const auto header = this->control.GetHeader();
    const auto heading = [&](const wchar_t* key) {
        return wtl::ListView::HeaderWidth(header, Localize(key).c_str());
    };
    std::vector<int> widths;
    for (const auto& column : columns) {
        widths.push_back(heading(column.labelKey));
    }
    widths.push_back(heading(L"library"));

    /* the currently playing row uses the bold face. measure both fonts,
    including their fallback glyphs for ratings. */
    const wtl::TextMetrics normal(this->control);
    const wtl::TextMetrics active(this->control, bold);
    const auto width = [&](std::wstring_view text) {
        return std::max(normal.Width(text), active.Width(text));
    };
    widths[0] = std::max(widths[0], width(L"999") + inset);
    auto& time = widths[TrackSortRows::TimeColumn];
    time = std::max(time, width(std::wstring(minuteDigits, L'8') + L":88") + inset);
    auto& rating = widths[TrackSortRows::RatingColumn];
    rating = std::max(rating, 5 * width(L"\u2605") + inset);
    this->list.SetColumnMinimums(std::move(widths));
    this->list.FitColumns(this->list.FittedWidth());
}

void TrackList::ShowLibraryColumn(bool show) {
    constexpr int column = TrackSortRows::LibraryColumn;
    if (show == (control.GetHeader().GetItemCount() > column)) {
        return;
    }

    const int width = list.FittedWidth();
    // Insert or remove the header and fit the remaining columns in one paint.
    wtl::ScopedRedrawPause pause(control);
    if (show) {
        const int initialWidth = width ? std::max(1, width / 7) : 15;
        control.InsertColumn(
            column, Localize(L"library").c_str(), LVCFMT_LEFT, libraryColumnWidth ? libraryColumnWidth : initialWidth);
    }
    else {
        libraryColumnWidth = control.GetColumnWidth(column);
        control.DeleteColumn(column);
    }

    list.FitColumns(width);
}

size_t TrackList::SourceRow(size_t row) const {
    return sortedRows.SourceRow(row);
}

std::optional<api::Track> TrackList::DisplayRow(size_t row) const {
    if (auto track = sortedRows.Track(row)) {
        return track;
    }

    return this->window ? this->window->CachedTrack(row) : std::nullopt;
}

std::wstring TrackList::CellText(int index, int column, const std::optional<api::Track>& row) const {
    if (column == TrackSortRows::LibraryColumn) {
        return libraryLabel(SourceRow(index));
    }
    if (column < 0 || size_t(column) >= std::size(columns)) {
        return {};
    }
    std::wstring text;

    if (row) {
        switch (column) {
            case 0:
                if (auto number = row->TrackNumber()) {
                    text = std::to_wstring(*number);
                }
                break;
            case TrackSortRows::TitleColumn:
                text = wtl::Wide(row->Title());
                break;
            case 2:
                text = wtl::Wide(row->Artist());
                break;
            case 3:
                text = wtl::Wide(row->Album());
                break;
            case 4:
                text = wtl::Wide(row->Genre());
                break;
            case TrackSortRows::TimeColumn:
                if (auto duration = row->Duration(); duration && duration->count() < static_cast<double>(INT64_MAX)) {
                    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(*duration).count();
                    wchar_t buffer[32];
                    swprintf_s(buffer, L"%lld:%02lld", seconds / 60, seconds % 60);
                    text = buffer;
                }
                break;
            case TrackSortRows::RatingColumn:
                if (auto rating = row->Rating()) {
                    for (int star = 0; star < 5; ++star) {
                        if (star) {
                            text += L' ';
                        }

                        text += star < *rating ? L'\u2605' : L'\u00b7';
                    }
                }
                break;
        }
    }

    return text;
}

mc_result TrackList::LoadVisible() {
    if (window && sortedRows.Size() == 0 && window->Result().Size()) {
        auto first = (size_t) std::max(0, control.GetTopIndex());
        auto last = first + (size_t) std::max(1, control.GetCountPerPage());
        constexpr size_t prefetchRows = 128;
        window->SetViewport(first, last, prefetchRows);

        return window->Load();
    }

    return MC_OK;
}

void TrackList::Install(api::Context& context, api::TrackList found, std::function<void(mc_result)> report) {
    window = std::make_unique<api::TrackListWindow>(context, std::move(found),
        std::vector<std::string> { MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST,
            MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_GENRE, MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_RATING,
            MC_TRACK_FIELD_SOURCE_ID },
        [this, report](size_t offset, size_t count, mc_result statusCode) {
            if (!sortedRows.Size()) {
                list.RedrawVisible(offset, count);
            }

            if (statusCode != MC_OK && statusCode != MC_ERROR_CANCELLED) {
                report(statusCode);
            }
        });
    ShowWindowRows();
}

int TrackList::RowCount() const {
    return this->window ? static_cast<int>(std::min<size_t>(this->window->Result().Size(), INT_MAX)) : 0;
}

void TrackList::ShowWindowRows() {
    this->control.SetItemCountEx(RowCount(), LVSICF_NOSCROLL);

    // Restore before LoadVisible chooses the first page of metadata.
    if (pendingPosition) {
        pendingPosition->Restore(control);
        pendingPosition.reset();
    }
}

void TrackList::ReadSortPage(api::Context& context, bool manual, size_t version, int column, bool descending,
    TrackSortRows rows, SortedResult done, ReportError report, std::function<void()> complete) {
    if (rows.Size() == window->Result().Size()) {
        rows.Sort(column, descending);

        TrackSortRows previous;
        if (manual) {
            previous = std::exchange(this->sortedRows, std::move(rows));
        }
        else {
            done(rows.TrackIds());
        }

        ++this->generation;
        if (previous.Size()) {
            RemapQueueSelection(this->control, previous, this->sortedRows);
        }
        else {
            this->control.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        }
        this->control.Invalidate(FALSE);
        UpdateSortHeader(column, descending);
        complete();
        return;
    }

    api::TrackRange range { rows.Size(), std::min<size_t>(SortPageSize, window->Result().Size() - rows.Size()),
        { MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_GENRE,
            MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_RATING, MC_TRACK_FIELD_SOURCE_ID } };
    if (!manual) {
        range.fields = { MC_TRACK_FIELD_TRACK };
    }

    window->Result().Read(context, range,
        [this, &context, version, column, descending, manual, rows = std::move(rows), done = std::move(done),
            report = std::move(report),
            complete = std::move(complete)](mc_result result, api::TrackPage page, std::string_view) mutable {
            if (version != generation) {
                return;
            }

            if (result != MC_OK || !page.Size()) {
                report(result);
                return;
            }

            rows.Append(page, column, libraryLabel);

            try {
                ReadSortPage(context, manual, version, column, descending, std::move(rows), done, report, complete);
            }
            catch (const api::Error& e) {
                report(e.Result());
            }
        });
}

void TrackList::ApplySort(
    api::Context& context, bool manual, SortedResult done, ReportError report, std::function<void()> complete) {
    int column = manual ? manualColumn : sortColumn;
    bool descending = manual ? manualDescending : reverseOrder;

    if (column >= 0 && (manual || column == 0) && window->Result().Size()) {
        UpdateSortHeader(-1, false);
        ReadSortPage(context, manual, generation, column, descending, {}, std::move(done), std::move(report),
            std::move(complete));
    }
    else {
        UpdateSortHeader(column, descending);
        complete();
    }
}

bool TrackList::SelectSort(int column, bool manual) {
    if (column < 0 || column >= control.GetHeader().GetItemCount()) {
        return false;
    }

    CancelScrollRestore();
    auto& selected = manual ? manualColumn : sortColumn;
    auto& descending = manual ? manualDescending : reverseOrder;
    descending = selected == column && !descending;
    selected = column;

    if (!manual) {
        order = columns[column].order;
    }

    return true;
}

void TrackList::ResetLibrarySort() {
    CancelScrollRestore();
    sortColumn = -1;
    reverseOrder = false;
    order = MC_TRACK_SEARCH_ALBUM;
    UpdateSortHeader(-1, false);
}

COLORREF TrackList::RowColor(int row, bool playing, bool selected, bool unavailable) {
    const auto& palette = wtl::Theme::Current();
    const COLORREF selection = wtl::Theme::IsDark() ? palette.selection : GetSysColor(COLOR_HIGHLIGHT);
    if (!playing) {
        if (selected) {
            return selection;
        }
        const auto surface = row % 2 ? palette.surfaceAlt : palette.surface;
        if (!unavailable) {
            return surface;
        }

        // Tint the theme's own stripe so adjacent offline rows stay distinct.
        const auto warning = wtl::Theme::IsDark() ? RGB(255, 115, 80) : RGB(208, 56, 16);
        return RGB((5 * GetRValue(surface) + GetRValue(warning)) / 6, (5 * GetGValue(surface) + GetGValue(warning)) / 6,
            (5 * GetBValue(surface) + GetBValue(warning)) / 6);
    }

    if (wtl::Theme::IsDark()) {
        return wtl::Theme::Current().activeRow;
    }

    // The gutter and the list body need exactly the same selection tint.
    constexpr int tint = 40;
    return RGB(std::min(255, GetRValue(selection) + tint), std::min(255, GetGValue(selection) + tint),
        std::min(255, GetBValue(selection) + tint));
}
