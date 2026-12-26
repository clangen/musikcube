#include "fixture.h"
#include <stdexcept>

namespace api = musik::core::api;

namespace {
    void Check(bool ok, const char* description) {
        if (!ok) {
            throw std::runtime_error(description);
        }
    }

}

int main() {
    using P = api::Predicate;
    auto schema = smart::test::Schema();
    smart::Draft draft;
    const smart::Rule* error = nullptr;
    api::TrackPredicateQuery output;
    auto valid = [&] {
        return !draft.Build(schema, output, error);
    };

    draft.Load(smart::test::NestedQuery(), schema);
    Check(valid() && output.predicate.children.back().number == 2000000001, "shared playlist preserves seconds");
    draft = {};
    auto first = draft.Add(nullptr, false, schema);
    Check(first->field == "future_text" && !valid() && error == first, "unknown field with known input type");
    Check(first->op == MC_PRED_CONTAINS, "new text rules default to contains");
    first->SetField(schema, "rating");
    Check(first->op == MC_PRED_GE, "numeric fields keep their first comparison");
    first->SetField(schema, "tag:mood");
    Check(first->op == MC_PRED_CONTAINS, "switching to a tag defaults to contains");
    first->value = "X";
    Check(valid(), "new field");
    auto nested = draft.Add(draft.root.get(), true, schema);
    Check(!valid() && error == nested && draft.root->children.front().get() == first, "stable row identity");

    api::TrackPredicateQuery saved {
        P::AllOf({ P::AtLeast("rating", 4),
            P::Not(P::AnyOf({ P::Equals("tag:mood", "%_\xe2\x98\x85"), P::Equals("future_text", "Test") })),
            { MC_PRED_BEFORE, "last_played", {}, 1751797485 } }),
        MC_TRACK_SEARCH_LAST_PLAYED_ASC, 50
    };
    draft.Load(saved, schema);
    Check(valid() && output.order == saved.order && output.maxTracks == 50, "order and limit round trip");
    auto& negated = output.predicate.children[1];
    Check(negated.op == MC_PRED_NOT && negated.children.size() == 1 && negated.children.front().op == MC_PRED_ANY &&
            negated.children.front().children.front().op == MC_PRED_EQ &&
            negated.children.front().children.front().text == "%_\xe2\x98\x85",
        "negated group and missing tag key");
    Check(output.predicate.children.back().number == 1751797485, "exact UTC timestamp");

    auto& date = *draft.root->children.back();
    date.SetTest(schema, MC_PRED_OLDER_THAN_DAYS);
    Check(!valid() && error == &date && date.value.empty(), "absolute timestamp cannot become days");
    for (auto value : { "0", "-1", "90.5", "36501", "12345678901234567890" }) {
        date.value = value;
        Check(!valid(), "strict day bounds");
    }
    date.value = "90";
    Check(valid() && output.predicate.children.back().number == 90, "relative days");
    date.SetTest(schema, MC_PRED_IS_MISSING);
    Check(valid() && date.value.empty() && !output.predicate.children.back().number, "missing has no value");

    draft.limit = std::to_string(INT32_MAX);
    Check(valid(), "maximum track limit");
    draft.limit = std::to_string(int64_t(INT32_MAX) + 1);
    Check(!valid(), "limit bounds");
    draft.limited = false;
    Check(valid() && !output.maxTracks, "disabled limit");
    schema.orders.pop_back();
    Check(!valid(), "unsupported saved order");

    schema = smart::test::Schema();
    draft.Load({ P::MatchAll() }, schema);
    Check(draft.Unfiltered() && valid() && output.predicate.op == MC_PRED_MATCH_ALL, "reopen without filters");
    auto leaf = draft.Add(nullptr, true, schema);
    auto group = draft.root->children.front().get();
    Check(draft.root->children.size() == 1 && !draft.Unfiltered(), "first filter replaces match all");
    Check(draft.Remove(group, leaf) == group && !valid() && error == group, "empty nested group needs a rule");
    draft.root->negations = 1;
    draft.Remove(draft.root.get(), group);
    Check(draft.Unfiltered() && valid() && output.predicate.op == MC_PRED_MATCH_ALL, "remove final filter");

    draft.Load({ P::Not(P::MatchAll()) }, schema);
    Check(!draft.Unfiltered() && valid() && output.predicate.op == MC_PRED_NOT, "preserve negated match all");
    draft.Add(nullptr, false, schema);
    Check(draft.root->children.size() == 2 && draft.root->children.front()->negations == 1,
        "adding a sibling preserves a negated root");
    draft.Load({ P::AtLeast("rating", 4) }, schema);
    draft.Remove(nullptr, draft.root.get());
    Check(draft.Unfiltered() && valid(), "remove a standalone SDK rule");
    draft.Load({ P::AllOf({}) }, schema);
    Check(!valid(), "an invalid saved group never implies all tracks");

    draft.Load({ P::Not(P::Not(P::Equals("tag:MissingKey", "Exact"))) }, schema);
    Check(valid() && output.predicate.children.front().op == MC_PRED_NOT &&
            output.predicate.children.front().children.front().field == "tag:MissingKey",
        "repeated negations preserve exact tag keys");
    draft.Load({ P::Equals("unknown", "value") }, schema);
    Check(!valid() && error == draft.root.get(), "unsupported saved fields block saving");
}
