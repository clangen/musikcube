#pragma once
#include "shared/wtl-controls.h"
#include "shared/controls/list-position.h"
#include "shared/controls/list-view.h"
#include <musikcore/library.hpp>
#include <array>
#include <map>
#include <optional>
#include <set>

enum class CategoryField { Genre, Artist, Album };

class CategoryBrowser {
public:
    /* a tab remembers its filters, selection and scroll position.
    page caches and outstanding reads belong to the active library. */
    struct FieldView {
        std::map<size_t, musik::core::api::CategoryEntry> selectedRows;
        std::optional<musik::core::api::CategoryEntry> pinned;
        std::optional<musik::core::api::CategoryEntry> selectedEntry;
        std::vector<musik::core::api::CategorySelection> selections;
        std::string search;
        std::wstring nameFilter;
        size_t total = 0;
        bool initialized = false;
        std::optional<wtl::ListPosition> position;
    };

    struct View {
        std::array<FieldView, 3> fields;
        std::vector<musik::core::api::CategorySelection> constraints;
    };

    View TakeView();
    void RestoreView(View view);
    bool Busy() const;
    bool Select(CategoryField field, int row);
    bool TypeFilter(CategoryField field, wchar_t character);
    bool HasNameFilter(CategoryField field) const { return !this->State(field).nameFilter.empty(); }
    void Reset();
    void ClearFilters();
    void ResolveFilters(std::function<void()> complete, bool invalidate = false);
    std::vector<musik::core::api::CategorySelection> EffectiveSelections(
        const std::vector<musik::core::api::CategorySelection>& selections,
        std::optional<CategoryField> excluded = std::nullopt) const;
    void Bind(musik::core::api::Context& context, const musik::core::api::Library& selectedLibrary,
        std::function<void(mc_result)> report, std::function<void()> scheduleRetry,
        std::function<void(CategoryField)> selectionReady);
    void Refresh(std::string_view filter, bool selectionUpdate = false, bool retrying = false,
        const std::array<std::string, 3>& revealNames = {});
    void LoadVisible();
    void RevealCategories(const std::array<std::string, 3>& names);
    void RetryPages();
    int RowCount(CategoryField field) const;
    const musik::core::api::CategoryEntry* Entry(CategoryField field, int row) const;
    CListViewCtrl artists, albums, genres;
    std::array<wtl::ListView, 3> lists;
    CStatic artistHeading, albumHeading, genreHeading;
    size_t categoryGeneration = 0;
    std::vector<musik::core::api::CategorySelection> constraints;
    bool updatingCategories = false;

private:
    struct FieldRefresh;

    struct VisiblePages {
        size_t offset;
        size_t limit;
    };

    struct PendingReveal {
        size_t index;
        int top;
    };

    struct PageState : FieldView {
        std::optional<musik::core::api::CategoryEntry> FindSelection(int64_t key) const;

        std::map<size_t, musik::core::api::CategoryEntry> entries;
        std::set<size_t> pending;
        std::set<size_t> failed;
        std::set<size_t> retryPending;
        std::set<size_t> validationPages;
        std::map<size_t, unsigned> retryCounts;
        std::string revealName;
        std::optional<PendingReveal> pendingReveal;
        std::vector<int64_t> matchingKeys;
        size_t filterGeneration = 0;
        bool loading = false;
        bool selectionPending = false;
    };

    static constexpr size_t PageSize = 100;
    static std::string_view FieldKey(CategoryField field);
    static const wchar_t* HeadingKey(CategoryField field);
    static VisiblePages PagesInView(CListViewCtrl list, bool pinned);

    PageState& State(CategoryField field) { return this->states[static_cast<size_t>(field)]; }
    const PageState& State(CategoryField field) const { return this->states[static_cast<size_t>(field)]; }
    CListViewCtrl& List(CategoryField field);
    CStatic& Heading(CategoryField field);
    void ResetSelection(CategoryField field);
    void ResolveFilter(CategoryField field, std::function<void()> complete);

    std::optional<CategoryField> ClearInvalidSelections(std::string_view filter, bool sameScope, bool selectionUpdate);
    void RequestRefresh(FieldRefresh&& request);
    void ApplyRefresh(FieldRefresh& request, musik::core::api::CategoryPage page);
    void RestoreSelection(FieldRefresh& request, std::optional<size_t> anchorIndex);
    void UpdateHeading(CategoryField field);

    void LoadPage(CategoryField field, size_t offset);
    void RevealCategory(CategoryField field, size_t version);
    void TryReveal(CategoryField field);
    void ValidateSelectionPages(CategoryField field);
    void PageFailed(CategoryField field, size_t offset, mc_result error);
    void InitialPageFailed(mc_result error);

    std::array<PageState, 3> states;
    musik::core::api::Context* context = nullptr;
    const musik::core::api::Library* library = nullptr;
    std::function<void(mc_result)> report;
    std::function<void()> scheduleRetry;
    std::function<void(CategoryField)> selectionReady;
    size_t lastRefreshGeneration = 0;
    unsigned initialRetryCount = 0;
    bool initialRetryPending = false;
    bool restoringView = false;
};
