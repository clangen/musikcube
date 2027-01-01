#include "category-browser.h"
#include "app/settings/localization.h"
#include <algorithm>
#include <climits>

namespace api = musik::core::api;

std::string_view CategoryBrowser::FieldKey(CategoryField field) {
    switch (field) {
        case CategoryField::Genre:
            return MC_TRACK_FIELD_GENRE;
        case CategoryField::Artist:
            return MC_TRACK_FIELD_ARTIST;
        case CategoryField::Album:
            return MC_TRACK_FIELD_ALBUM;
    }

    return {};
}

const wchar_t* CategoryBrowser::HeadingKey(CategoryField field) {
    return field == CategoryField::Genre ? L"genres" : field == CategoryField::Artist ? L"artists" : L"albums";
}

CListViewCtrl& CategoryBrowser::List(CategoryField field) {
    return field == CategoryField::Genre ? this->genres : field == CategoryField::Artist ? this->artists : this->albums;
}

CStatic& CategoryBrowser::Heading(CategoryField field) {
    return field == CategoryField::Genre ? this->genreHeading
        : field == CategoryField::Artist ? this->artistHeading
                                         : this->albumHeading;
}

int CategoryBrowser::RowCount(CategoryField field) const {
    const auto& state = State(field);
    if (!state.initialized) {
        return 0;
    }

    /* reserve rows for the all entry and any selection outside the filter. */
    return static_cast<int>(std::min<size_t>(state.total, INT_MAX - 2)) + 1 + state.pinned.has_value();
}

const api::CategoryEntry* CategoryBrowser::Entry(CategoryField field, int row) const {
    if (row <= 0) {
        return nullptr;
    }

    const auto& state = State(field);
    size_t index = static_cast<size_t>(row - 1);

    if (state.pinned) {
        if (index == 0) {
            return &*state.pinned;
        }

        --index;
    }

    auto selected = state.selectedRows.find(index);

    if (selected != state.selectedRows.end()) {
        return &selected->second;
    }

    auto found = state.entries.find(index);

    return found == state.entries.end() ? nullptr : &found->second;
}

CategoryBrowser::View CategoryBrowser::TakeView() {
    View view;
    view.constraints = std::move(this->constraints);

    for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
        auto& saved = view.fields[static_cast<size_t>(field)];
        saved = std::move(static_cast<FieldView&>(State(field)));

        /* a second tab switch can interrupt the first before any rows arrive. */
        if (!saved.position && List(field).GetItemCount()) {
            saved.position = wtl::ListPosition::Capture(List(field));
        }
    }

    return view;
}

void CategoryBrowser::RestoreView(View view) {
    this->constraints = std::move(view.constraints);
    for (size_t i = 0; i < this->states.size(); ++i) {
        static_cast<FieldView&>(this->states[i]) = std::move(view.fields[i]);
    }

    this->restoringView = true;
}

void CategoryBrowser::Reset() {
    this->restoringView = false;
    ++this->categoryGeneration;
    this->context = nullptr;
    this->library = nullptr;
    this->initialRetryPending = false;
    this->constraints.clear();

    this->updatingCategories = true;
    for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
        /* filter requests have a separate generation from page reads. */
        auto& state = State(field);
        const auto nextFilter = state.filterGeneration + 1;
        state = {};
        state.filterGeneration = nextFilter;
        List(field).SetItemCountEx(0, 0);
        Heading(field).SetWindowText(Localize(HeadingKey(field)).c_str());
    }
    this->updatingCategories = false;
}

bool CategoryBrowser::Busy() const {
    return std::any_of(this->states.begin(), this->states.end(), [](const PageState& state) {
        return state.loading || state.selectionPending;
    });
}

bool CategoryBrowser::Select(CategoryField field, int row) {
    auto& list = List(field);
    auto& state = State(field);

    if (!state.validationPages.empty()) {
        state.selectionPending = true;
        ValidateSelectionPages(field);

        return false;
    }

    const int totalRows = list.GetItemCount();
    const int selectedCount = list.GetSelectedCount();
    const bool all = totalRows > 0 && selectedCount == totalRows;

    if (row == 0 && !all) {
        this->updatingCategories = true;
        list.SetItemState(-1, 0, LVIS_SELECTED);
        list.SetItemState(0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        this->updatingCategories = false;
    }
    else if (!all && selectedCount > 1 && list.GetItemState(0, LVIS_SELECTED)) {
        this->updatingCategories = true;
        list.SetItemState(0, 0, LVIS_SELECTED);
        this->updatingCategories = false;
    }

    std::vector<int64_t> keys;
    std::set<size_t> missingPages;

    if (!all && row != 0) {
        for (int selected = list.GetNextItem(-1, LVNI_SELECTED); selected >= 0;
            selected = list.GetNextItem(selected, LVNI_SELECTED))
        {
            if (!selected) {
                continue;
            }

            const auto* entry = Entry(field, selected);

            if (!entry) {
                size_t index = static_cast<size_t>(selected - 1 - static_cast<int>(!!state.pinned));
                missingPages.insert(index / PageSize * PageSize);
            }
            else {
                keys.push_back(entry->key);
                size_t index = static_cast<size_t>(selected - 1);

                if (state.pinned && index == 0) {
                    continue;
                }

                index -= !!state.pinned;
                state.selectedRows.insert_or_assign(index, *entry);
                state.selectedEntry = *entry;
            }
        }
    }

    if (!missingPages.empty()) {
        state.selectionPending = true;

        for (auto offset : missingPages) {
            if (state.pending.size() >= 4) {
                break;
            }

            LoadPage(field, offset);
        }

        return false;
    }

    state.selectionPending = false;

    if (!all && keys.empty()) {
        this->updatingCategories = true;
        list.SetItemState(0, LVIS_SELECTED, LVIS_SELECTED);
        this->updatingCategories = false;
    }

    for (auto it = state.selectedRows.begin(); it != state.selectedRows.end();) {
        int position = static_cast<int>(it->first + 1 + !!state.pinned);

        if (all || !(list.GetItemState(position, LVIS_SELECTED) & LVIS_SELECTED)) {
            it = state.selectedRows.erase(it);
        }
        else {
            ++it;
        }
    }

    auto prior = std::find_if(this->constraints.begin(), this->constraints.end(), [field](const auto& selection) {
        return selection.field == FieldKey(field);
    });
    this->constraints.erase(prior, this->constraints.end());

    for (auto key : keys) {
        this->constraints.push_back({ FieldKey(field), key });
    }

    return true;
}

void CategoryBrowser::ResetSelection(CategoryField field) {
    auto& state = State(field);
    state.validationPages.clear();
    state.selectedRows.clear();
    state.selectionPending = false;
    auto first = std::find_if(this->constraints.begin(), this->constraints.end(), [field](const auto& selection) {
        return selection.field == FieldKey(field);
    });
    this->constraints.erase(first, this->constraints.end());
    auto& list = List(field);
    this->updatingCategories = true;
    list.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    list.SetItemState(0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    this->updatingCategories = false;

    if (this->selectionReady) {
        this->selectionReady(field);
    }
}
