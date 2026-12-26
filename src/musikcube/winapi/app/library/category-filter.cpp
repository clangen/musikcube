#include "category-browser.h"
#include "shared/text/encoding.h"
#include <algorithm>
#include <limits>
#include <memory>

namespace api = musik::core::api;

void CategoryBrowser::ClearFilters() {
    for (auto& state : this->states) {
        state.position.reset();
        state.nameFilter.clear();
        state.matchingKeys.clear();
        ++state.filterGeneration;
    }
}

bool CategoryBrowser::TypeFilter(CategoryField field, wchar_t character) {
    auto& filter = State(field).nameFilter;

    if (character == 27) {
        if (filter.empty()) {
            return false;
        }

        filter.clear();
    }
    else if (character == 8) {
        if (filter.empty()) {
            return true;
        }

        filter.pop_back();

        if (!filter.empty() && filter.back() >= 0xd800 && filter.back() <= 0xdbff) {
            filter.pop_back();
        }
    }
    else if (character >= 32) {
        filter.push_back(character);
    }
    else {
        return false;
    }

    auto prior = std::find_if(this->constraints.begin(), this->constraints.end(), [field](const auto& item) {
        return item.field == FieldKey(field);
    });
    this->constraints.erase(prior, this->constraints.end());

    return true;
}

std::vector<api::CategorySelection> CategoryBrowser::EffectiveSelections(
    const std::vector<api::CategorySelection>& selections, std::optional<CategoryField> excluded) const {
    auto result = selections;

    for (auto field : { CategoryField::Genre, CategoryField::Artist, CategoryField::Album }) {
        const auto& state = State(field);

        const auto matchesField = [field](const auto& item) {
            return item.field == FieldKey(field);
        };

        if (excluded == field || state.nameFilter.empty() ||
            std::any_of(selections.begin(), selections.end(), matchesField))
        {
            continue;
        }

        for (auto key : state.matchingKeys) {
            result.push_back({ FieldKey(field), key });
        }
    }

    return result;
}

void CategoryBrowser::ResolveFilter(CategoryField field, std::function<void()> complete) {
    auto& state = State(field);
    const auto version = ++state.filterGeneration;
    state.matchingKeys.clear();

    if (state.nameFilter.empty()) {
        complete();
        return;
    }

    /* collect every matching key before applying the filter so the
    other lists never see a partial result. */
    auto keys = std::make_shared<std::vector<int64_t>>();
    auto next = std::make_shared<std::function<void(size_t)>>();
    const auto term = wtl::Utf8(state.nameFilter);
    *next = [this, field, version, term, keys, complete, next](size_t offset) {
        api::RelatedCategoriesQuery query;
        query.field = FieldKey(field);
        query.nameFilter = term;
        query.offset = offset;
        constexpr size_t pageSize = 512;
        query.limit = pageSize;

        try {
            this->library->GetRelatedCategories(*this->context, query,
                [this, field, version, keys, complete, next, offset](
                    mc_result result, api::CategoryPage page, std::string_view) {
                    if (version != State(field).filterGeneration) {
                        *next = {};
                        return;
                    }

                    if (result != MC_OK || page.total > MC_LIBRARY_FILTER_MAX_SELECTIONS ||
                        (page.entries.empty() && offset < page.total))
                    {
                        *next = {};
                        this->report(result != MC_OK ? result : MC_ERROR_INVALID_ARGUMENT);
                        return;
                    }

                    for (const auto& entry : page.entries) {
                        keys->push_back(entry.key);
                    }

                    if (keys->size() < page.total) {
                        (*next)(keys->size());
                        return;
                    }

                    if (keys->empty()) {
                        keys->push_back(std::numeric_limits<int64_t>::max());
                    }

                    State(field).matchingKeys = std::move(*keys);
                    *next = {};
                    complete();
                });
        }
        catch (const api::Error& error) {
            *next = {};
            this->report(error.Result());
        }
    };

    (*next)(0);
}
