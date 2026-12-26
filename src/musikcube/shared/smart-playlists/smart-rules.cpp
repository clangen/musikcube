#include "smart-rules.h"
#include <algorithm>
#include <charconv>

namespace smart {
    std::optional<int64_t> Number(std::string_view text) {
        if (text.empty()) {
            return {};
        }
        int64_t value;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc() || parsed.ptr != end) {
            return {};
        }
        return value;
    }

    void Rule::SetField(const api::TrackPredicateQuerySchema& schema, std::string key) {
        field = std::move(key);
        value.clear();
        if (schema.FindTest(field, MC_PRED_CONTAINS)) {
            op = MC_PRED_CONTAINS;
            return;
        }
        auto tests = schema.TestsFor(field);
        op = tests.empty() ? MC_PRED_EQ : tests.front().op;
    }

    void Rule::SetTest(const api::TrackPredicateQuerySchema& schema, mc_predicate_op next) {
        auto before = schema.FindTest(field, op);
        auto after = schema.FindTest(field, next);
        if (!before || !after || before->operand != after->operand || after->operand == MC_OPERAND_NONE) {
            value.clear();
        }
        op = next;
    }

    namespace {
        std::unique_ptr<Rule> ReadRule(const api::Predicate& node, const api::TrackPredicateQuerySchema& schema) {
            auto result = std::make_unique<Rule>();
            auto current = &node;

            // Keep repeated NOT wrappers intact when reopening existing definitions.
            while (current->op == MC_PRED_NOT && current->children.size() == 1) {
                current = &current->children.front();
                ++result->negations;
            }
            result->op = current->op;
            result->field = current->field;

            if (auto test = schema.FindTest(current->field, current->op)) {
                if (test->operand == MC_OPERAND_TEXT) {
                    result->value = current->text;
                }
                else if (test->operand != MC_OPERAND_NONE) {
                    result->value = std::to_string(current->number);
                }
            }
            for (const auto& child : current->children) {
                result->children.push_back(ReadRule(child, schema));
            }
            return result;
        }

        struct Builder {
            const api::TrackPredicateQuerySchema& schema;
            const Rule*& invalid;

            const wchar_t* Write(const Rule& rule, api::Predicate& output) {
                invalid = &rule;
                auto* node = &output;
                for (unsigned i = 0; i < rule.negations; ++i) {
                    node->op = MC_PRED_NOT;
                    node = &node->children.emplace_back();
                }
                node->op = rule.op;

                if (rule.Group()) {
                    if (rule.children.empty()) {
                        return L"smart_group_empty";
                    }
                    for (const auto& child : rule.children) {
                        if (auto error = Write(*child, node->children.emplace_back())) {
                            return error;
                        }
                    }
                    return nullptr;
                }
                if (rule.op == MC_PRED_MATCH_ALL) {
                    return nullptr;
                }

                auto test = schema.FindTest(rule.field, rule.op);
                if (!test || test->operand > MC_OPERAND_DAYS) {
                    return L"smart_unsupported";
                }

                node->field = rule.field;
                if (test->operand == MC_OPERAND_TEXT) {
                    if (rule.value.empty()) {
                        return L"smart_enter_value";
                    }
                    node->text = rule.value;
                }
                else if (test->operand != MC_OPERAND_NONE) {
                    auto value = Number(rule.value);
                    if (!value || *value < test->minimum || *value > test->maximum) {
                        return L"smart_bad_number";
                    }
                    node->number = *value;
                }
                return nullptr;
            }
        };
    }

    void Draft::Load(const api::TrackPredicateQuery& query, const api::TrackPredicateQuerySchema& schema) {
        root = ReadRule(query.predicate, schema);
        order = query.order;
        limited = query.maxTracks != 0;
        limit = limited ? std::to_string(query.maxTracks) : "50";
    }

    Rule* Draft::Add(Rule* parent, bool group, const api::TrackPredicateQuerySchema& schema) {
        // Replace an unrestricted root with the first rule. A single SDK-created
        // test, on the other hand, becomes a sibling of the new rule.
        if (!parent) {
            auto previous = Unfiltered() ? nullptr : std::move(root);
            root = std::make_unique<Rule>();
            if (previous) {
                root->children.push_back(std::move(previous));
            }
            parent = root.get();
        }

        auto& child = parent->children.emplace_back(std::make_unique<Rule>());
        if (group) {
            return Add(child.get(), false, schema);
        }
        child->SetField(schema, schema.fields.front().key);
        return child.get();
    }

    Rule* Draft::Remove(Rule* parent, Rule* rule) {
        if (parent) {
            auto& children = parent->children;
            auto found = std::find_if(children.begin(), children.end(), [rule](const auto& child) {
                return child.get() == rule;
            });
            if (found == children.end()) {
                return parent;
            }
            children.erase(found);
            if (parent != root.get() || !children.empty()) {
                return parent;
            }
        }

        else if (root.get() != rule || !rule || rule->Group()) {
            return root.get();
        }

        // Only deleting the last top-level rule clears the filter. Empty
        // nested groups remain incomplete and must be filled or removed.
        root = std::make_unique<Rule>();
        root->op = MC_PRED_MATCH_ALL;
        return root.get();
    }

    const wchar_t* Draft::Build(
        const api::TrackPredicateQuerySchema& schema, api::TrackPredicateQuery& query, const Rule*& invalid) const {
        invalid = nullptr;
        query = {};
        if (!root || std::find(schema.orders.begin(), schema.orders.end(), order) == schema.orders.end()) {
            return L"smart_unsupported";
        }
        query.order = order;
        if (limited) {
            auto value = Number(limit);
            if (!value || *value < 1 || *value > INT32_MAX) {
                return L"smart_limit_error";
            }
            query.maxTracks = static_cast<uint32_t>(*value);
        }
        Builder builder { schema, invalid };
        if (auto error = builder.Write(*root, query.predicate)) {
            return error;
        }
        invalid = nullptr;
        return nullptr;
    }
}
