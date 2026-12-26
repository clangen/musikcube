/*
Copyright (c) 2026 musikcube contributors

All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

- Redistributions of source code must retain the above copyright notice,
  this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
  notice, this list of conditions and the following disclaimer in the
  documentation and/or other materials provided with the distribution.

- Neither the name of the author nor the names of other contributors may
  be used to endorse or promote products derived from this software
  without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
*/

#include "SmartPlaylistRules.h"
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
        this->field = std::move(key);
        this->value.clear();
        if (schema.FindTest(this->field, MC_PRED_CONTAINS)) {
            this->op = MC_PRED_CONTAINS;
            return;
        }
        auto tests = schema.TestsFor(this->field);
        this->op = tests.empty() ? MC_PRED_EQ : tests.front().op;
    }

    void Rule::SetTest(const api::TrackPredicateQuerySchema& schema, mc_predicate_op next) {
        auto before = schema.FindTest(this->field, this->op);
        auto after = schema.FindTest(this->field, next);
        if (!before || !after || before->operand != after->operand || after->operand == MC_OPERAND_NONE) {
            this->value.clear();
        }
        this->op = next;
    }

    namespace {
        std::unique_ptr<Rule> ReadRule(const api::Predicate& node, const api::TrackPredicateQuerySchema& schema) {
            auto result = std::make_unique<Rule>();
            auto current = &node;

            /* repeated NOT nodes must survive a round trip through the editor. */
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
                this->invalid = &rule;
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
                        if (auto error = this->Write(*child, node->children.emplace_back())) {
                            return error;
                        }
                    }
                    return nullptr;
                }
                if (rule.op == MC_PRED_MATCH_ALL) {
                    return nullptr;
                }

                auto test = this->schema.FindTest(rule.field, rule.op);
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
        this->root = ReadRule(query.predicate, schema);
        this->order = query.order;
        this->limited = query.maxTracks != 0;
        this->limit = this->limited ? std::to_string(query.maxTracks) : "50";
    }

    Rule* Draft::Add(Rule* parent, bool group, const api::TrackPredicateQuerySchema& schema) {
        /* an existing single test becomes a sibling of the new rule. */
        if (!parent) {
            auto previous = this->Unfiltered() ? nullptr : std::move(this->root);
            this->root = std::make_unique<Rule>();
            if (previous) {
                this->root->children.push_back(std::move(previous));
            }
            parent = this->root.get();
        }

        auto& child = parent->children.emplace_back(std::make_unique<Rule>());
        if (group) {
            return this->Add(child.get(), false, schema);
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
            if (parent != this->root.get() || !children.empty()) {
                return parent;
            }
        }

        else if (this->root.get() != rule || !rule || rule->Group()) {
            return this->root.get();
        }

        /* only removing the last top-level rule clears the filter. */
        this->root = std::make_unique<Rule>();
        this->root->op = MC_PRED_MATCH_ALL;
        return this->root.get();
    }

    const wchar_t* Draft::Build(
        const api::TrackPredicateQuerySchema& schema, api::TrackPredicateQuery& query, const Rule*& invalid) const
    {
        invalid = nullptr;
        query = {};
        if (!this->root || std::find(schema.orders.begin(), schema.orders.end(), this->order) == schema.orders.end()) {
            return L"smart_unsupported";
        }
        query.order = this->order;
        if (this->limited) {
            auto value = Number(this->limit);
            if (!value || *value < 1 || *value > INT32_MAX) {
                return L"smart_limit_error";
            }
            query.maxTracks = static_cast<uint32_t>(*value);
        }
        Builder builder { schema, invalid };
        if (auto error = builder.Write(*this->root, query.predicate)) {
            return error;
        }
        invalid = nullptr;
        return nullptr;
    }
}
