#pragma once
#include <musikcore/library.hpp>
#include <memory>

namespace smart {
    namespace api = musik::core::api;

    // Keep a draft separate from the submit-ready SDK value. An unfinished
    // numeric input must never silently become zero (unrated, never played).
    struct Rule {
        std::string field, value;
        mc_predicate_op op = MC_PRED_ALL;
        unsigned negations = 0;
        std::vector<std::unique_ptr<Rule>> children;

        bool Group() const { return op == MC_PRED_ALL || op == MC_PRED_ANY; }
        void SetField(const api::TrackPredicateQuerySchema& schema, std::string key);
        void SetTest(const api::TrackPredicateQuerySchema& schema, mc_predicate_op next);
    };

    struct Draft {
        std::unique_ptr<Rule> root;
        mc_track_search_order order = MC_TRACK_SEARCH_ALBUM;
        bool limited = false;
        std::string limit = "50";

        void Load(const api::TrackPredicateQuery& query, const api::TrackPredicateQuerySchema& schema);
        Rule* Add(Rule* parent, bool group, const api::TrackPredicateQuerySchema& schema);
        Rule* Remove(Rule* parent, Rule* rule);
        bool Unfiltered() const { return root && root->op == MC_PRED_MATCH_ALL && !root->negations; }

        // Return a localization key on failure. The first invalid node can
        // be marked in the rule tree without moving the input focus.
        const wchar_t* Build(
            const api::TrackPredicateQuerySchema& schema, api::TrackPredicateQuery& query, const Rule*& invalid) const;
    };

    std::optional<int64_t> Number(std::string_view text);
}
