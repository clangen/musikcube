#include "category-browser.h"
#include "shared/text/encoding.h"
#include <algorithm>

namespace api = musik::core::api;

/* skip the all row and any pinned selection. include the partially
visible bottom row, and request whole pages for the cache. */
CategoryBrowser::VisiblePages CategoryBrowser::PagesInView(CListViewCtrl list, bool pinned) {
    const size_t first = std::max(0, list.GetTopIndex() - 1 - static_cast<int>(pinned));
    const size_t last = first + std::max(1, list.GetCountPerPage());
    const size_t offset = first / PageSize * PageSize;
    return { offset, (last / PageSize + 1) * PageSize - offset };
}

void CategoryBrowser::LoadVisible() {
    for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
        auto& state = State(field);
        auto& list = List(field);

        if (state.loading || !list.IsWindowVisible() || !state.total) {
            continue;
        }

        const auto pages = PagesInView(list, state.pinned.has_value());
        const size_t end = std::min(state.total, pages.offset + pages.limit);
        for (size_t offset = pages.offset; offset < end; offset += PageSize) {
            LoadPage(field, offset);
        }
    }
}

void CategoryBrowser::ValidateSelectionPages(CategoryField field) {
    auto& state = State(field);

    for (auto offset : state.validationPages) {
        if (state.pending.size() >= 4) {
            break;
        }

        LoadPage(field, offset);
    }
}

void CategoryBrowser::LoadPage(CategoryField field, size_t offset) {
    auto& state = State(field);

    if (!this->context || !this->library || state.loading || offset >= state.total || state.pending.count(offset) ||
        state.failed.count(offset) || state.retryPending.count(offset) || state.entries.count(offset))
    {
        return;
    }

    api::RelatedCategoriesQuery query;
    query.field = FieldKey(field);
    auto nameFilter = wtl::Utf8(state.nameFilter);
    query.nameFilter = nameFilter;
    query.filter.trackFilter = state.search;
    query.filter.selections = EffectiveSelections(state.selections, field);
    query.offset = offset;
    query.limit = PageSize;
    const auto version = this->categoryGeneration;
    state.pending.insert(offset);

    try {
        this->library->GetRelatedCategories(*this->context, query,
            [this, version, field, offset](mc_result result, api::CategoryPage page, std::string_view) {
                if (version != this->categoryGeneration) {
                    return;
                }

                auto& current = State(field);
                current.pending.erase(offset);

                if (result != MC_OK) {
                    PageFailed(field, offset, result);
                    return;
                }

                if (page.total != current.total) {
                    /* the library changed while this page was loading. fetch the new rows together. */
                    auto search = current.search;
                    auto onError = this->report;
                    auto retry = this->scheduleRetry;
                    auto onSelectionReady = this->selectionReady;
                    Refresh(*this->context, *this->library, search, std::move(onError), std::move(retry),
                        std::move(onSelectionReady));
                    return;
                }

                if (current.validationPages.count(offset)) {
                    auto first = current.selectedRows.lower_bound(offset);
                    auto last = current.selectedRows.lower_bound(offset + PageSize);

                    for (auto it = first; it != last; ++it) {
                        size_t local = it->first - offset;

                        if (local >= page.entries.size() || page.entries[local].key != it->second.key) {
                            ResetSelection(field);
                            return;
                        }
                    }

                    current.validationPages.erase(offset);
                }

                for (size_t i = 0; i < page.entries.size(); ++i) {
                    size_t index = offset + i;
                    int row = static_cast<int>(index + 1 + !!current.pinned);

                    if (List(field).GetItemState(row, LVIS_SELECTED) & LVIS_SELECTED) {
                        current.selectedRows.insert_or_assign(index, page.entries[i]);
                    }

                    current.entries.insert_or_assign(index, std::move(page.entries[i]));
                }

                current.retryCounts.erase(offset);
                auto& list = List(field);
                this->lists[static_cast<size_t>(field)].RedrawVisible(
                    offset + 1 + !!current.pinned, page.entries.size());

                /* keep both the current and destination pages until the
                list can scroll. then trim around the new viewport. */
                TryReveal(field);
                if (!current.pendingReveal) {
                    size_t top =
                        static_cast<size_t>(std::max(0, list.GetTopIndex() - 1 - static_cast<int>(!!current.pinned)));
                    size_t firstKept = top / PageSize > 3 ? (top / PageSize - 3) * PageSize : 0;
                    size_t lastKept = (top / PageSize + 5) * PageSize;
                    current.entries.erase(current.entries.begin(), current.entries.lower_bound(firstKept));
                    current.entries.erase(current.entries.lower_bound(lastKept), current.entries.end());
                }

                ValidateSelectionPages(field);

                if (current.selectionPending && current.validationPages.empty() && this->selectionReady) {
                    this->selectionReady(field);
                }

                LoadVisible();
            });
    }
    catch (const api::Error& error) {
        state.pending.erase(offset);
        PageFailed(field, offset, error.Result());
    }
}

void CategoryBrowser::PageFailed(CategoryField field, size_t offset, mc_result error) {
    auto& state = State(field);
    constexpr unsigned maxRetries = 5;

    if ((error == MC_ERROR_BUSY || error == MC_ERROR_QUEUE_FULL) && state.retryCounts[offset]++ < maxRetries) {
        state.retryPending.insert(offset);
        this->scheduleRetry();
        return;
    }

    state.retryCounts.erase(offset);
    state.failed.insert(offset);
    state.pendingReveal.reset();

    if (state.selectionPending || state.validationPages.count(offset)) {
        ResetSelection(field);
    }

    this->report(error);
}

void CategoryBrowser::InitialPageFailed(mc_result error) {
    constexpr unsigned maxRetries = 5;

    if ((error == MC_ERROR_BUSY || error == MC_ERROR_QUEUE_FULL) && this->initialRetryCount < maxRetries) {
        if (!this->initialRetryPending) {
            this->initialRetryPending = true;
            ++this->initialRetryCount;
            this->scheduleRetry();
        }

        return;
    }

    this->report(error);
}

void CategoryBrowser::RetryPages() {
    if (this->initialRetryPending && this->context && this->library) {
        auto search = this->states[0].search;
        auto onError = this->report;
        auto retry = this->scheduleRetry;
        auto onSelectionReady = this->selectionReady;
        Refresh(*this->context, *this->library, search, std::move(onError), std::move(retry),
            std::move(onSelectionReady), false, true);
        return;
    }

    for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
        auto& state = State(field);
        state.retryPending.clear();
        TryReveal(field);
        ValidateSelectionPages(field);

        if (state.selectionPending && state.validationPages.empty() && this->selectionReady) {
            this->selectionReady(field);
        }
    }

    LoadVisible();
}

void CategoryBrowser::RevealCategories(const std::array<std::string, 3>& names) {
    for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
        auto& state = State(field);
        state.pendingReveal.reset();
        state.revealName = names[static_cast<size_t>(field)];

        if (state.initialized && !state.loading) {
            RevealCategory(field, this->categoryGeneration);
        }
    }
}

void CategoryBrowser::TryReveal(CategoryField field) {
    auto& state = State(field);
    if (!state.pendingReveal) {
        return;
    }

    auto& list = List(field);
    const auto [index, top] = *state.pendingReveal;
    if (list.GetTopIndex() != top || index >= state.total) {
        /* the user scrolled while the query was in flight. */
        state.pendingReveal.reset();
        return;
    }

    /* `EnsureVisible()` can put the target at either edge of the list.
    load the surrounding rows first so even a page boundary never
    leaves a whole pane of placeholders during session restore. */
    const size_t rows = std::max(1, list.GetCountPerPage()) + 1;
    const size_t first = index > rows ? index - rows : 0;
    const size_t last = std::min(state.total - 1, index + rows);
    for (size_t offset = first / PageSize * PageSize; offset <= last; offset += PageSize) {
        if (state.failed.count(offset)) {
            state.pendingReveal.reset();
            return;
        }
        if (!state.entries.count(offset)) {
            LoadPage(field, offset);
            return;
        }
    }

    state.pendingReveal.reset();
    const auto target = state.entries.find(index);
    if (target != state.entries.end() && target->second.value == state.revealName) {
        list.EnsureVisible(static_cast<int>(index + 1 + !!state.pinned), FALSE);
    }
}

void CategoryBrowser::RevealCategory(CategoryField field, size_t version) {
    auto& state = State(field);
    const auto& name = state.revealName;

    if (name.empty()) {
        return;
    }

    const auto cached = std::find_if(state.entries.begin(), state.entries.end(), [&](const auto& entry) {
        return entry.second.value == name;
    });

    const int top = List(field).GetTopIndex();
    if (cached != state.entries.end()) {
        state.pendingReveal = PendingReveal { cached->first, top };
        TryReveal(field);
        return;
    }

    std::string pattern = "^";

    for (char ch : name) {
        if (std::string_view(R"(\.^$|()[]{}*+?)").find(ch) != std::string_view::npos) {
            pattern += '\\';
        }

        pattern += ch;
    }

    pattern += '$';

    api::CategoryNameQuery lookup;
    lookup.field = FieldKey(field);
    lookup.nameFilter = pattern;
    lookup.nameMatchMode = MC_TRACK_SEARCH_REGEX;
    lookup.limit = PageSize;

    try {
        this->library->FilterCategoriesByName(*this->context, lookup,
            [this, field, version, top, name](mc_result result, api::CategoryPage page, std::string_view) {
                if (version != this->categoryGeneration || result == MC_ERROR_CANCELLED ||
                    State(field).revealName != name)
                {
                    return;
                }

                if (result != MC_OK) {
                    this->report(result);
                    return;
                }

                auto entry = std::find_if(page.entries.begin(), page.entries.end(), [&](const auto& item) {
                    return item.value == name;
                });

                if (entry == page.entries.end()) {
                    return;
                }

                api::RelatedCategoriesQuery query;
                query.field = FieldKey(field);
                query.anchorKey = entry->key;
                query.limit = 1;

                try {
                    this->library->GetRelatedCategories(*this->context, query,
                        [this, field, version, top, name](
                            mc_result status, api::CategoryPage anchored, std::string_view) {
                            if (version != this->categoryGeneration || status == MC_ERROR_CANCELLED ||
                                State(field).revealName != name)
                            {
                                return;
                            }

                            if (status != MC_OK) {
                                this->report(status);
                                return;
                            }

                            if (anchored.anchorIndex) {
                                State(field).pendingReveal = PendingReveal { *anchored.anchorIndex, top };
                                TryReveal(field);
                            }
                        });
                }
                catch (const api::Error& error) {
                    this->report(error.Result());
                }
            });
    }
    catch (const api::Error& error) {
        this->report(error.Result());
    }
}
