#include "app/main-window.h"
#include "shared/controls/list-view-model.h"
#include "track-placeholders.h"

namespace {
    void DrawLabel(HDC dc, RECT cell, const std::wstring& text, UINT alignment = DT_LEFT) {
        DrawTextW(dc, text.c_str(), -1, &cell, alignment | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

/* the model provides the same labels for native text requests and
custom drawing. page caches and pending reads stay with the library. */
class MainWindow::LibraryListModel : public wtl::ListViewModel {
protected:
    explicit LibraryListModel(MainWindow& owner)
    : owner(owner) {}

    void BeginRow(const Row& row, COLORREF background, bool playing, bool bold = false) const {
        const auto& palette = wtl::Theme::Current();
        SetDCBrushColor(row.dc, background);
        FillRect(row.dc, &row.bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetBkMode(row.dc, TRANSPARENT);
        SetTextColor(row.dc,
            playing            ? palette.activeRowText
                : row.selected ? palette.selectionText
                               : palette.foreground);
        SelectObject(row.dc, this->owner.FontFor(row.window, playing || bold));
    }

    MainWindow& owner;
};

class MainWindow::CategoryListModel final : public LibraryListModel {
public:
    CategoryListModel(MainWindow& owner, CategoryField field)
    : LibraryListModel(owner)
    , field(field) {}

    int Count() const override { return this->owner.categories.RowCount(this->field); }

    std::wstring Text(int index, int) const override {
        return Label(index, this->owner.categories.Entry(this->field, index));
    }

private:
    void Prefetch(int, int) override { this->owner.RequestCategoryPages(); }

    std::wstring Label(int index, const api::CategoryEntry* entry) const {
        if (!index) {
            return Localize(this->field == CategoryField::Genre ? L"all_genres"
                    : this->field == CategoryField::Artist      ? L"all_artists"
                                                                : L"all_albums");
        }
        if (!entry) {
            this->owner.RequestCategoryPages();
            return L"...";
        }

        auto label = wtl::Wide(entry->value);
        if (label.find_first_not_of(L" \t\n\r\f\v") == std::wstring::npos) {
            return Localize(L"unknown");
        }
        return label;
    }

    bool DrawRow(const Row& row) const override {
        const auto* entry = this->owner.categories.Entry(this->field, row.index);
        const auto& playback = this->owner.transport;
        const auto& name = this->field == CategoryField::Genre ? playback.playingGenre
            : this->field == CategoryField::Artist             ? playback.playingArtist
                                                               : playback.playingAlbum;
        const bool playing = playback.hasActiveTrack && entry && !name.empty() && entry->value == name;
        BeginRow(row, TrackList::RowColor(0, playing, row.selected, false), playing, row.index == 0);

        RECT cell = row.Cell(0);
        InsetCell(cell, wtl::DisplayScale::For(row.window, this->owner.frameLayout.zoomPercent));
        DrawLabel(row.dc, cell, Label(row.index, entry));
        wtl::ListView::FinishRow(row.window, row.dc, row.bounds, row.index, row.selected, {});
        return true;
    }

    void DrawGutter(HWND list, HDC dc) const override { wtl::ListView::PaintEmptyArea(list, dc); }

    CategoryField field;
};

class MainWindow::TrackListModel final : public LibraryListModel {
public:
    explicit TrackListModel(MainWindow& owner)
    : LibraryListModel(owner) {}

    int Count() const override { return this->owner.trackList.RowCount(); }

    std::wstring Text(int index, int column) const override {
        const auto track = ReadRow(index);
        /* the visible title is a placeholder when offline. expose a
        meaningful status to screen readers instead. */
        if (column == TrackSortRows::TitleColumn && this->owner.IsUnavailable(index, track)) {
            return Localize(L"track_unavailable");
        }
        return this->owner.trackList.CellText(index, column, track);
    }

private:
    void Prefetch(int, int) override { this->owner.RequestVisible(); }

    std::optional<api::Track> ReadRow(int index) const {
        auto track = this->owner.trackList.DisplayRow(index);
        if (!track) {
            this->owner.RequestVisible();
        }
        return track;
    }

    wtl::ListView::DropMarker Marker() const {
        return { this->owner.dropTrackRow, this->owner.dropAfter, this->owner.Scale(2) };
    }

    void DrawRating(HDC dc, RECT cell, const api::Track& track) const {
        const auto rating = track.Rating().value_or(0);
        const int width = this->owner.RatingSlotPixels(cell.right - cell.left);
        for (int star = 0; star < 5 && width > 0; ++star) {
            RECT slot { cell.left, cell.top, cell.left + width, cell.bottom };
            DrawTextW(dc, star < rating ? L"\u2605" : L"\u00b7", 1, &slot,
                DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            cell.left += width;
        }
    }

    bool DrawRow(const Row& row) const override {
        /* look up the cached track once per row. its library can go
        offline before the page containing its metadata is replaced. */
        auto track = ReadRow(row.index);
        const bool playing = this->owner.IsActiveTrack(row.index);
        const bool unavailable = this->owner.IsUnavailable(row.index, track);
        BeginRow(row, TrackList::RowColor(row.index, playing, row.selected, unavailable), playing);
        if (unavailable) {
            track.reset();
        }

        const auto scale = wtl::DisplayScale::For(row.window, this->owner.frameLayout.zoomPercent);
        std::optional<TrackPlaceholders> placeholders;
        if (!track) {
            placeholders.emplace(row.index, scale);
        }

        const int count = Header_GetItemCount(row.header);
        for (int column = 0; column < count; ++column) {
            RECT cell = row.Cell(column);
            InsetCell(cell, scale);

            /* keep the library name visible even when metadata is missing. */
            if (placeholders && column != TrackSortRows::LibraryColumn) {
                placeholders->Add(column, cell);
            }
            else if (track && column == TrackSortRows::RatingColumn) {
                DrawRating(row.dc, cell, *track);
            }
            else {
                const auto text = this->owner.trackList.CellText(row.index, column, track);
                DrawLabel(row.dc, cell, text, column == TrackSortRows::TimeColumn ? DT_RIGHT : DT_LEFT);
            }
        }

        if (placeholders) {
            placeholders->Draw(row.dc);
        }
        wtl::ListView::FinishRow(row.window, row.dc, row.bounds, row.index, row.selected, Marker());
        return true;
    }

    void DrawGutter(HWND, HDC dc) const override {
        this->owner.trackList.list.PaintGutter(
            dc,
            [this](int index, bool selected) {
                const auto track = this->owner.trackList.DisplayRow(index);
                return TrackList::RowColor(
                    index, this->owner.IsActiveTrack(index), selected, this->owner.IsUnavailable(index, track));
            },
            Marker());
    }
};

LRESULT MainWindow::OnListNotify(int, LPNMHDR header, BOOL& handled) {
    if (header->idFrom == Tracks) {
        return TrackListModel(*this).Notify(*header, handled);
    }
    return CategoryListModel(*this, CategoryFor(header->idFrom)).Notify(*header, handled);
}
