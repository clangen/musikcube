#include "category-browser.h"
#include "app/settings/localization.h"
#include "shared/text/encoding.h"
#include <algorithm>

namespace api = musik::core::api;

namespace {
    /* the filters for a field are the selections made before it.
    changing an earlier selection can reorder every row in this field. */
    bool SameFilters(const CategoryBrowser::FieldView& view, std::string_view filter,
        const std::vector<api::CategorySelection>& selections, size_t count) {
        return view.initialized && view.search == filter && view.selections.size() == count &&
            std::equal(
                view.selections.begin(), view.selections.end(), selections.begin(), [](const auto& a, const auto& b) {
                    return a.field == b.field && a.key == b.key;
                });
    }
}

/* keep the selection that belongs to this request until its reply arrives.
the user can change fields or switch libraries while the query runs. */
struct CategoryBrowser::FieldRefresh {
    CategoryField field;
    size_t version;
    bool selectionCleared;
    VisiblePages pages { 0, PageSize };
    std::optional<int64_t> selected;
    std::optional<api::CategoryEntry> oldSelection;
    std::map<size_t, api::CategoryEntry> selectedRows;
    size_t previousTotal = 0;
};

std::optional<api::CategoryEntry> CategoryBrowser::PageState::FindSelection(int64_t key) const {
    if (this->pinned && this->pinned->key == key) {
        return this->pinned;
    }

    /* prefer the current page over the copy saved when the row was selected. */
    for (const auto* rows : { &this->entries, &this->selectedRows }) {
        for (const auto& row : *rows) {
            if (row.second.key == key) {
                return row.second;
            }
        }
    }

    if (this->selectedEntry && this->selectedEntry->key == key) {
        return this->selectedEntry;
    }
    return std::nullopt;
}

std::optional<CategoryField> CategoryBrowser::ClearInvalidSelections(
    std::string_view filter, bool sameScope, bool selectionUpdate) {
    for (auto group = this->constraints.begin(); group != this->constraints.end();) {
        auto end = std::find_if(group, this->constraints.end(), [&](const auto& item) {
            return item.field != group->field;
        });

        /* a single selection can be located by key. multiple selections
        also need the saved row positions to still refer to the same items. */
        if (end - group > 1) {
            for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
                if (group->field != FieldKey(field)) {
                    continue;
                }

                const auto& state = State(field);
                const bool pinned = state.pinned && std::any_of(group, end, [&](const auto& item) {
                    return item.key == state.pinned->key;
                });
                const size_t known = state.selectedRows.size() + static_cast<size_t>(pinned);

                if (!sameScope || (!selectionUpdate && state.pinned) ||
                    !SameFilters(state, filter, this->constraints, group - this->constraints.begin()) ||
                    known != static_cast<size_t>(end - group))
                {
                    this->constraints.erase(group, this->constraints.end());
                    return field;
                }
                break;
            }
        }

        group = end;
    }
    return std::nullopt;
}

void CategoryBrowser::Refresh(api::Context& contextValue, const api::Library& selectedLibrary, std::string_view filter,
    std::function<void(mc_result)> reportValue, std::function<void()> retryValue,
    std::function<void(CategoryField)> selectionReadyValue, bool selectionUpdate, bool retrying,
    const std::array<std::string, 3>& revealNames) {
    /* a returning tab keeps its selections. fresh pages still need
    to confirm that each selected key is at the saved position. */
    const bool sameScope = this->restoringView ||
        (this->context == &contextValue && this->library == &selectedLibrary &&
            this->lastRefreshGeneration == this->categoryGeneration);
    this->restoringView = false;
    this->context = &contextValue;
    this->library = &selectedLibrary;
    this->report = std::move(reportValue);
    this->scheduleRetry = std::move(retryValue);
    this->selectionReady = std::move(selectionReadyValue);
    this->initialRetryPending = false;

    if (!retrying) {
        this->initialRetryCount = 0;
    }

    const auto clearedField = retrying ? std::nullopt : ClearInvalidSelections(filter, sameScope, selectionUpdate);
    const auto version = ++this->categoryGeneration;
    this->lastRefreshGeneration = version;

    for (auto field : { CategoryField::Artist, CategoryField::Album, CategoryField::Genre }) {
        auto& state = State(field);
        state.pendingReveal.reset();
        if (!retrying) {
            state.revealName = revealNames[static_cast<size_t>(field)];
        }

        const auto current =
            std::find_if(this->constraints.begin(), this->constraints.end(), [field](const auto& selection) {
                return selection.field == FieldKey(field);
            });
        const bool scopeUnchanged =
            sameScope && SameFilters(state, filter, this->constraints, current - this->constraints.begin());

        state.pending.clear();
        state.retryPending.clear();
        state.retryCounts.clear();
        if (selectionUpdate && !state.loading && state.validationPages.empty() && scopeUnchanged) {
            continue;
        }

        FieldRefresh request { field, version, clearedField == field };
        if (current != this->constraints.end()) {
            request.selected = current->key;
            request.oldSelection = state.FindSelection(current->key);
            const auto end = std::find_if(current, this->constraints.end(), [field](const auto& selection) {
                return selection.field != FieldKey(field);
            });

            if (end - current > 1 && scopeUnchanged && !state.pinned &&
                state.selectedRows.size() == static_cast<size_t>(end - current))
            {
                request.selectedRows = state.selectedRows;
                request.previousTotal = state.total;
            }
        }
        else if (scopeUnchanged && !state.pinned && !state.position) {
            /* session restore may have scrolled far from the first page.
            replace the visible pages together on a background refresh. */
            request.pages = PagesInView(List(field), false);
        }

        state.search = std::string(filter);
        state.selections.assign(this->constraints.begin(), current);
        state.loading = true;
        state.selectionPending = false;
        RequestRefresh(std::move(request));
    }

    LoadVisible();
}

void CategoryBrowser::RequestRefresh(FieldRefresh&& request) {
    const auto field = request.field;
    auto& state = State(field);
    const auto nameFilter = wtl::Utf8(state.nameFilter);
    api::RelatedCategoriesQuery query;
    query.field = FieldKey(field);
    query.nameFilter = nameFilter;
    query.filter.trackFilter = state.search;
    query.filter.selections = EffectiveSelections(state.selections, field);
    query.anchorKey = request.selected;
    query.offset = request.pages.offset;
    query.limit = std::min<size_t>(request.pages.limit, MC_CATEGORY_QUERY_MAX_LIMIT);

    try {
        this->library->GetRelatedCategories(*this->context, query,
            [this, request = std::move(request)](mc_result result, api::CategoryPage page, std::string_view) mutable {
                if (request.version != this->categoryGeneration) {
                    return;
                }

                State(request.field).loading = false;
                if (result != MC_OK) {
                    InitialPageFailed(result);
                    return;
                }

                ApplyRefresh(request, std::move(page));
            });
    }
    catch (const api::Error& error) {
        state.loading = false;
        InitialPageFailed(error.Result());
    }
}

void CategoryBrowser::ApplyRefresh(FieldRefresh& request, api::CategoryPage page) {
    const auto field = request.field;
    const auto offset = request.pages.offset;
    auto& current = State(field);

    /* an indexer notification can repeat the same results.
    compare both keys and labels before repainting. */
    const bool sameRows = current.initialized && !current.pinned && !request.selected && !current.position &&
        current.selectedRows.empty() && current.total == page.total &&
        (current.entries.empty() || current.entries.begin()->first == offset) &&
        std::equal(page.entries.begin(), page.entries.end(), current.entries.begin(), current.entries.end(),
            [](const auto& next, const auto& prior) {
                return prior.second.key == next.key && prior.second.value == next.value;
            });
    if (!sameRows) {
        current.entries.clear();
        for (size_t i = 0; i < page.entries.size(); ++i) {
            current.entries.emplace(offset + i, std::move(page.entries[i]));
        }
    }

    current.selectedRows.clear();
    current.validationPages.clear();
    current.pending.clear();
    current.failed.clear();
    current.total = page.total;
    current.initialized = true;
    current.pinned = request.selected && !page.anchorIndex ? std::move(request.oldSelection) : std::nullopt;

    RestoreSelection(request, page.anchorIndex);
    UpdateHeading(field);

    if (!sameRows) {
        List(field).Invalidate(FALSE);
    }
    ValidateSelectionPages(field);
    LoadVisible();
    RevealCategory(field, request.version);

    if ((current.selectionPending || request.selectionCleared) && this->selectionReady) {
        this->selectionReady(field);
    }
}

void CategoryBrowser::RestoreSelection(FieldRefresh& request, std::optional<size_t> anchorIndex) {
    const auto field = request.field;
    auto& current = State(field);
    auto& list = List(field);
    const bool restoreMultiple = !request.selectedRows.empty();
    bool invalidRestore = restoreMultiple && (current.total != request.previousTotal || !anchorIndex);
    if (restoreMultiple) {
        current.pinned.reset();
    }

    /* updating the native selection sends notifications synchronously.
    ignore them until the selection and scroll position agree. */
    this->updatingCategories = true;
    const int rows = RowCount(field);
    if (list.GetItemCount() != rows) {
        list.SetItemCountEx(rows, LVSICF_NOSCROLL);
    }

    int selection = -1;
    if (request.selected && anchorIndex && *anchorIndex < static_cast<size_t>(rows - 1)) {
        selection = static_cast<int>(*anchorIndex + 1);
    }
    else if (current.pinned) {
        selection = 1;
    }

    if (list.GetSelectedCount() || list.GetNextItem(-1, LVNI_FOCUSED) >= 0) {
        list.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    }

    if (restoreMultiple && !invalidRestore) {
        current.selectedRows = std::move(request.selectedRows);

        /* verify loaded rows now and queue the remaining pages for validation. */
        for (const auto& [index, value] : current.selectedRows) {
            auto loaded = current.entries.find(index);

            if ((index < PageSize && loaded == current.entries.end()) ||
                (loaded != current.entries.end() && loaded->second.key != value.key))
            {
                invalidRestore = true;
                break;
            }

            int row = static_cast<int>(index + 1);
            list.SetItemState(row, LVIS_SELECTED, LVIS_SELECTED);
            current.validationPages.insert(index / PageSize * PageSize);
        }

        current.validationPages.erase(0);

        if (!invalidRestore && !current.selectedRows.empty()) {
            list.EnsureVisible(static_cast<int>(current.selectedRows.begin()->first + 1), FALSE);
        }
    }
    else if (selection >= 0) {
        list.SetItemState(selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        list.SetSelectionMark(selection);
        list.EnsureVisible(selection, FALSE);
    }

    if (current.position) {
        current.position->Restore(list);
        current.position.reset();
    }

    this->updatingCategories = false;

    if (invalidRestore) {
        ResetSelection(field);
    }
}

void CategoryBrowser::UpdateHeading(CategoryField field) {
    const auto& current = State(field);
    auto heading =
        Localize(HeadingKey(field)) + L" (" + std::to_wstring(current.total) + L" " + Localize(L"visible") + L")";
    if (!current.nameFilter.empty()) {
        heading += L" (filter: '" + current.nameFilter + L"')";
    }

    auto& label = Heading(field);
    std::wstring previous(label.GetWindowTextLength() + 1, L'\0');
    previous.resize(label.GetWindowText(previous.data(), static_cast<int>(previous.size())));
    if (previous != heading) {
        label.SetWindowText(heading.c_str());
    }
}
