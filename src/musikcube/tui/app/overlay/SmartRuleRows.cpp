#include <stdafx.h>
#include "SmartPlaylistOverlay.h"
#include "PlaylistOverlays.h"
#include <app/model/SmartPlaylistDate.h>
#include <app/overlay/TrackOverlays.h>
#include <app/util/Hotkeys.h>
#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/InputOverlay.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/Screen.h>
#include <musikcore/common/String.h>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;

namespace {
    std::string testName(mc_predicate_op op) {
        static const std::map<mc_predicate_op, const char*> keys {
            { MC_PRED_ALL, "smart_all" },
            { MC_PRED_ANY, "smart_any" },
            { MC_PRED_MATCH_ALL, "smart_every" },
            { MC_PRED_EQ, "smart_equals" },
            { MC_PRED_CONTAINS, "smart_contains" },
            { MC_PRED_STARTS_WITH, "smart_starts" },
            { MC_PRED_IS_MISSING, "smart_missing" },
            { MC_PRED_LT, "smart_less" },
            { MC_PRED_LE, "smart_at_most" },
            { MC_PRED_GT, "smart_greater" },
            { MC_PRED_GE, "smart_at_least" },
            { MC_PRED_BEFORE, "smart_before" },
            { MC_PRED_ON_OR_AFTER, "smart_after" },
            { MC_PRED_IN_LAST_DAYS, "smart_recent" },
            { MC_PRED_OLDER_THAN_DAYS, "smart_older" },
        };
        const auto it = keys.find(op);
        return _TSTR(it == keys.end() ? "smart_unsupported" : it->second);
    }

    std::string fieldName(const std::string& field) {
        /* underscores in a custom tag are part of its name. */
        if (field.starts_with("tag:")) {
            return field;
        }
        auto name = field;
        std::replace(name.begin(), name.end(), '_', ' ');
        return name;
    }

    std::string sortName(mc_track_search_order order) {
        if (order == MC_TRACK_SEARCH_DURATION) {
            return _TSTR("smart_duration");
        }
        return order <= MC_TRACK_SEARCH_GENRE ? TrackOverlays::TrackSortName(order) : _TSTR("smart_unsupported");
    }

    std::string valueText(const smart::Rule& rule, mc_predicate_operand_kind operand) {
        if (operand == MC_OPERAND_UTC_SECONDS) {
            if (auto number = smart::Number(rule.value)) {
                return smartdate::Display(*number);
            }
        }
        return rule.value;
    }

    smart::Rule copyLeaf(const smart::Rule& rule) {
        return {
            .field = rule.field,
            .value = rule.value,
            .op = rule.op,
            .negations = rule.negations,
        };
    }
}

void SmartPlaylistOverlay::ShowMenu(PlaylistMenu& menu, const std::string& title, size_t selected) {
    this->child = menu.Show(title, this->prompts.CurrentToken(), selected);
}

void SmartPlaylistOverlay::Prompt(const std::string& title, const std::string& value, Input accept) {
    auto dialog = std::make_shared<InputOverlay>(_TSTR("button_cancel"), _TSTR("button_ok"));
    dialog->SetTitle(title)
        .SetWidth(_DIMEN("smart_input_width", 56))
        .SetAllowEmptyValue(true)
        .SetText(value)
        .SetInputAcceptedCallback(this->prompts.Wrap(std::move(accept)));
    this->child = dialog;
    App::Overlays().Push(dialog);
}

void SmartPlaylistOverlay::Confirm(const std::string& question, std::function<void()> accept) {
    auto dialog = std::make_shared<DialogOverlay>();
    dialog->SetTitle(_TSTR("smart_playlists"))
        .SetMessage(question)
        .AddButton("^[", "ESC", _TSTR("button_cancel"))
        .AddButton(
            "KEY_ENTER", "ENTER", _TSTR("button_yes"), this->prompts.Wrap([accept = std::move(accept)](std::string) {
                accept();
            }));
    this->child = dialog;
    App::Overlays().Push(dialog);
}

std::string SmartPlaylistOverlay::OwnerName() const {
    if (this->owner.ownership == MC_PLAYLIST_GLOBAL) {
        return _TSTR("smart_global");
    }
    if (!this->owner.source_id) {
        return _TSTR("smart_files");
    }
    for (const auto& source : this->sources) {
        if (source.id == this->owner.source_id) {
            return source.label;
        }
    }
    return _TSTR("smart_missing_source") + " #" + std::to_string(this->owner.source_id);
}

std::string SmartPlaylistOverlay::Describe(const smart::Rule& rule) const {
    std::string label;
    if (rule.negations) {
        label = _TSTR("smart_not") + " ";
        if (rule.negations > 1) {
            label += "×" + std::to_string(rule.negations) + " ";
        }
    }
    if (rule.Group() || rule.op == MC_PRED_MATCH_ALL) {
        return label + testName(rule.op);
    }
    label += fieldName(rule.field) + " " + testName(rule.op);
    const auto* spec = this->schema.FindTest(rule.field, rule.op);
    if (!spec && !rule.value.empty()) {
        label += " " + rule.value;
    }
    else if (spec && spec->operand != MC_OPERAND_NONE) {
        label += " " + (rule.value.empty() ? _TSTR("smart_blank") : valueText(rule, spec->operand));
        if (spec->operand == MC_OPERAND_DAYS || spec->operand == MC_OPERAND_SECONDS) {
            label += " " + _TSTR(spec->operand == MC_OPERAND_DAYS ? "smart_days" : "smart_seconds");
        }
    }
    return label;
}

void SmartPlaylistOverlay::AddRow(Row row, const std::string& text) {
    /* the list reports a visible index. keep each label paired with its
    setting or rule so collapsed descendants never receive the action. */
    this->rows.push_back(row);
    this->adapter->AddEntry(text);
}

void SmartPlaylistOverlay::AddRules(smart::Rule& rule, smart::Rule* parent, size_t depth) {
    const bool folded = this->collapsed.contains(&rule);
    /* deep groups still need room for the field and test on narrow screens. */
    const auto indent = std::min(depth * 2, static_cast<size_t>(std::max(0, Screen::GetWidth() / 3)));
    auto prefix = std::string(indent, ' ');
    prefix += rule.Group() ? (folded ? "[+] " : "[-] ") : "    ";
    this->AddRow({
        .item = Item::Rule,
        .rule = &rule,
        .parent = parent,
    }, prefix + this->Describe(rule));
    if (!folded) {
        for (const auto& child : rule.children) {
            this->AddRules(*child, &rule, depth + 1);
        }
    }
}

void SmartPlaylistOverlay::RefreshRows(const smart::Rule* focus) {
    auto index = this->list->GetSelectedIndex();
    this->adapter->Clear();
    this->rows.clear();
    const auto setting = [this](Item item, const char* label, const std::string& value) {
        this->AddRow({ .item = item }, " " + text::Align(_TSTR(label), text::AlignLeft, 10) + value);
    };
    setting(Item::Name, "smart_name", this->name.empty() ? _TSTR("smart_blank") : this->name);
    setting(Item::Owner, "smart_owner", this->OwnerName());
    setting(Item::Order, "smart_order", sortName(this->draft.order));
    setting(Item::Limit, "smart_limit", this->draft.limited ? this->draft.limit : _TSTR("smart_off"));
    this->AddRules(*this->draft.root, nullptr, 0);

    /* inserting or folding a sibling changes row numbers. the draft owns
    each rule separately, so its address stays stable across both operations. */
    if (focus) {
        for (size_t i = 0; i < this->rows.size(); ++i) {
            if (this->rows[i].rule == focus) {
                index = i;
                break;
            }
        }
    }
    this->list->OnAdapterChanged();
    index = index < this->rows.size() ? index : 0;
    this->list->SetSelectedIndex(index);
    if (!this->list->IsEntryVisible(index)) {
        this->list->ScrollTo(index);
    }
    this->list->Redraw();
}

void SmartPlaylistOverlay::FocusProblem() {
    if (this->invalid) {
        /* validation walks the whole tree, including rules hidden by a folded group. */
        this->collapsed.clear();
        this->RefreshRows(this->invalid);
    }
    else {
        this->list->SetSelectedIndex(this->name.empty() ? 0 : static_cast<size_t>(Item::Limit));
        this->list->ScrollTo(0);
    }
}

void SmartPlaylistOverlay::Changed(smart::Rule* focus) {
    this->dirty = true;
    this->RefreshRows(focus);
    this->Validate(false);
}

void SmartPlaylistOverlay::Actions(Row row) {
    PlaylistMenu menu;
    if (this->CanEdit()) {
        menu.Add(_TSTR("smart_change"), [this, row] {
            this->Edit(row);
        });
        menu.Add(_TSTR("smart_add"), [this, row] {
            this->AddRule(row);
        });
        if (row.rule && !this->draft.Unfiltered()) {
            menu.Add(_TSTR("smart_not"), [this, row] {
                this->Negate(row);
            });
            menu.Add(_TSTR("smart_remove"), [this, row] {
                this->RemoveRule(row);
            });
        }
        if (this->invalid) {
            menu.Add(_TSTR("smart_problem"), [this] {
                this->FocusProblem();
            });
        }
        if (this->CanSave()) {
            menu.Add(_TSTR("smart_save"), [this] {
                this->Save();
            });
        }
    }
    if (this->connected) {
        menu.Add(_TSTR("smart_refresh"), [this] {
            this->Refresh();
        });
        if (this->id) {
            menu.Add(_TSTR("smart_reload"), [this] {
                this->Confirm(_TSTR("smart_confirm_reload"), [this] {
                    this->Load(true);
                });
            });
        }
        if ((this->stale || this->unknown) && this->Writable() && this->ready && !this->unsupported) {
            menu.Add(_TSTR("smart_save_as"), [this] {
                this->Confirm(_TSTR("smart_confirm_new"), [this] {
                    /* detach the draft from the old revision before asking for
                    a name. even if the prompt is cancelled, save must create a copy. */
                    this->id = this->revision = 0;
                    this->stale = this->changedElsewhere = this->unknown = false;
                    this->Changed();
                    this->Edit({ .item = Item::Name });
                });
            });
        }
    }
    menu.Add(_TSTR("button_cancel"), [this] {
        this->Cancel();
    });
    this->ShowMenu(menu, _TSTR("smart_actions"));
}

void SmartPlaylistOverlay::OnActivated(ListWindow*, size_t index) {
    if (this->ready && !this->saving && !this->saveAfterCount && index < this->rows.size()) {
        this->Edit(this->rows[index]);
    }
}

void SmartPlaylistOverlay::Edit(Row row) {
    if (!this->CanEdit()) {
        this->SetStatus(row.rule ? this->Describe(*row.rule) : _TSTR("playlist_read_only"));
        return;
    }
    PlaylistMenu menu;
    if (row.item == Item::Name) {
        this->Prompt(_TSTR("playqueue_overlay_playlist_name_title"), this->name, [this](std::string name) {
            this->name = std::move(name);
            this->Changed();
        });
    }
    else if (row.item == Item::Owner) {
        /* a different source can expose different tags. keep the rules and
        validate them against the new owner's schema before counting again. */
        const auto choose = [this](mc_playlist_owner owner) {
            this->owner = owner;
            this->dirty = true;
            this->ReadSchema();
        };
        menu.Add(_TSTR("smart_global"), [choose] {
            choose({
                .ownership = MC_PLAYLIST_GLOBAL,
                .source_id = 0,
            });
        });
        menu.Add(_TSTR("smart_files"), [choose] {
            choose({
                .ownership = MC_PLAYLIST_SOURCE,
                .source_id = 0,
            });
        });
        for (const auto& source : this->sources) {
            if (source.id > 0) {
                menu.Add(source.label, [choose, id = source.id] {
                    choose({
                        .ownership = MC_PLAYLIST_SOURCE,
                        .source_id = id,
                    });
                });
            }
        }
        this->ShowMenu(menu, _TSTR("smart_owner"));
    }
    else if (row.item == Item::Order) {
        size_t selected = 0;
        for (size_t i = 0; i < this->schema.orders.size(); ++i) {
            const auto order = this->schema.orders[i];
            if (order == this->draft.order) {
                selected = i;
            }
            menu.Add(sortName(order), [this, order] {
                this->draft.order = order;
                this->Changed();
            });
        }
        this->ShowMenu(menu, _TSTR("smart_order"), selected);
    }
    else if (row.item == Item::Limit) {
        this->Prompt(
            _TSTR("smart_limit_prompt"), this->draft.limited ? this->draft.limit : "", [this](std::string value) {
                this->draft.limited = !value.empty();
                this->draft.limit = std::move(value);
                this->Changed();
            });
    }
    else if (row.rule->Group()) {
        for (auto mode : { MC_PRED_ALL, MC_PRED_ANY }) {
            menu.Add(testName(mode), [this, row, mode] {
                row.rule->op = mode;
                this->Changed(row.rule);
            });
        }
        this->ShowMenu(menu, _TSTR("smart_group"), row.rule->op == MC_PRED_ANY ? 1 : 0);
    }
    else if (row.rule->op == MC_PRED_MATCH_ALL) {
        this->AddRule(row);
    }
    else {
        /* edit a temporary leaf through the field, test and value prompts.
        committing in place keeps the selected rule and all surrounding negations. */
        const auto accept = [this, row](smart::Rule leaf) {
            leaf.negations = row.rule->negations;
            *row.rule = std::move(leaf);
            this->Changed(row.rule);
        };
        const auto* spec = this->schema.FindTest(row.rule->field, row.rule->op);
        if (spec && spec->operand != MC_OPERAND_NONE) {
            menu.Add(_TSTR("smart_change_value"), [this, row, accept] {
                this->PickValue(copyLeaf(*row.rule), accept);
            });
        }
        menu.Add(_TSTR("smart_change_test"), [this, row, accept] {
            this->PickTest(copyLeaf(*row.rule), accept);
        });
        menu.Add(_TSTR("smart_change_field"), [this, accept] {
            this->PickField(accept);
        });
        this->ShowMenu(menu, this->Describe(*row.rule));
    }
}

void SmartPlaylistOverlay::AddRule(Row row) {
    /* add inside a group or beside a leaf. a null parent lets the draft wrap
    a lone root rule in a group when the second rule is accepted. */
    auto* parent = row.rule ? (row.rule->Group() ? row.rule : row.parent) : this->draft.root.get();
    if (parent && !parent->Group()) {
        parent = nullptr;
    }
    /* finish the prompts before mutating the tree. cancelling any step leaves it intact. */
    PlaylistMenu menu;
    for (bool group : { false, true }) {
        menu.Add(_TSTR(group ? "smart_add_group" : "smart_add_rule"), [this, parent, group] {
            this->PickField([this, parent, group](smart::Rule leaf) {
                auto* added = this->draft.Add(parent, group, this->schema);
                *added = std::move(leaf);
                this->collapsed.erase(parent);
                this->Changed(added);
            });
        });
    }
    this->ShowMenu(menu, _TSTR("smart_add") + " · " + (parent ? this->Describe(*parent) : _TSTR("smart_root")));
}

void SmartPlaylistOverlay::RemoveRule(Row row) {
    if (!row.rule || this->draft.Unfiltered()) {
        return;
    }
    /* removing the last top-level rule clears the filter but keeps the limit.
    an empty nested group stays visible so the user can fill or remove it. */
    const bool clear = !row.parent || (row.parent == this->draft.root.get() && row.parent->children.size() == 1);
    auto remove = [this, row] {
        /* the removed subtree may contain several collapsed groups. */
        this->collapsed.clear();
        if (!row.parent && row.rule->Group()) {
            *row.rule = { .op = MC_PRED_MATCH_ALL };
            this->Changed(row.rule);
        }
        else {
            this->Changed(this->draft.Remove(row.parent, row.rule));
        }
    };
    if (clear) {
        this->Confirm(_TSTR("smart_confirm_clear") + " " + this->OwnerName() + "?", remove);
    }
    else if (row.rule->Group()) {
        this->Confirm(_TSTR("smart_confirm_group"), remove);
    }
    else {
        remove();
    }
}

void SmartPlaylistOverlay::Negate(Row row) {
    if (row.rule && !this->draft.Unfiltered()) {
        /* saved rules can have several nested negations. unwrap one per press. */
        row.rule->negations = row.rule->negations ? row.rule->negations - 1 : 1;
        this->Changed(row.rule);
    }
}

void SmartPlaylistOverlay::PickField(RuleEdit accept, std::string filter) {
    const auto term = sdk::str::ToLowerCopy(filter);
    PlaylistMenu menu;
    for (const auto& field : this->schema.fields) {
        if ((!term.empty() && sdk::str::ToLowerCopy(fieldName(field.key)).find(term) == std::string::npos) ||
            this->schema.TestsFor(field.key).empty())
        {
            continue;
        }
        menu.Add(fieldName(field.key), [this, accept, key = field.key] {
            smart::Rule rule;
            rule.SetField(this->schema, key);
            this->PickTest(std::move(rule), accept);
        });
    }
    menu.Add(_TSTR("smart_filter"), [this, accept, filter] {
        this->Prompt(_TSTR("smart_filter"), filter, [this, accept](std::string value) {
            this->PickField(accept, std::move(value));
        });
    });
    auto dialog = menu.Show(_TSTR("smart_field"), this->prompts.CurrentToken());
    this->child = dialog;
    /* start the filter with the typed character, including multibyte input.
    leave named keys and space to the list for navigation and selection. */
    dialog->SetKeyInterceptorCallback(
        [this, token = this->prompts.CurrentToken(), accept](ListOverlay* sender, const std::string& key) {
            if (!token.IsCurrent() || key.empty() || (key.size() > 1 && static_cast<unsigned char>(key[0]) < 128)) {
                return false;
            }
            if (key == " ") {
                return false;
            }
            sender->Dismiss();
            this->Prompt(_TSTR("smart_filter"), key, [this, accept](std::string value) {
                this->PickField(accept, std::move(value));
            });
            return true;
        });
}

void SmartPlaylistOverlay::PickTest(smart::Rule rule, RuleEdit accept) {
    auto leaf = std::make_shared<smart::Rule>(std::move(rule));
    PlaylistMenu menu;
    size_t index = 0;
    size_t selected = 0;
    for (const auto& spec : this->schema.TestsFor(leaf->field)) {
        if (leaf->op == spec.op) {
            selected = index;
        }
        menu.Add(testName(spec.op), [this, leaf, op = spec.op, accept] {
            leaf->SetTest(this->schema, op);
            this->PickValue(std::move(*leaf), accept);
        });
        ++index;
    }
    this->ShowMenu(menu, fieldName(leaf->field), selected);
}

void SmartPlaylistOverlay::PickValue(smart::Rule rule, RuleEdit accept) {
    const auto* spec = this->schema.FindTest(rule.field, rule.op);
    if (!spec) {
        this->SetStatus(_TSTR("smart_unsupported"));
        return;
    }
    if (spec->operand == MC_OPERAND_NONE) {
        accept(std::move(rule));
        return;
    }
    auto title = fieldName(rule.field) + " " + testName(rule.op);
    const auto initial = valueText(rule, spec->operand);
    /* dates are displayed in local time with an explicit offset. convert back
    to UTC seconds on acceptance and keep incomplete text for validation. */
    const auto apply = [field = rule.field, op = rule.op, kind = spec->operand, accept](std::string value) {
        if (kind == MC_OPERAND_UTC_SECONDS) {
            value = smartdate::Parse(value);
        }
        accept({
            .field = field,
            .value = std::move(value),
            .op = op,
        });
    };
    if (spec->operand == MC_OPERAND_RATING) {
        PlaylistMenu menu;
        size_t selected = 0;
        for (auto rating = spec->minimum; rating <= spec->maximum; ++rating) {
            auto text = std::to_string(rating);
            if (text == initial) {
                selected = static_cast<size_t>(rating - spec->minimum);
            }
            menu.Add(text, [apply, text] {
                apply(text);
            });
        }
        this->ShowMenu(menu, title, selected);
        return;
    }
    if (spec->operand == MC_OPERAND_UTC_SECONDS) {
        title = _TSTR("smart_date_prompt");
    }
    else if (spec->operand != MC_OPERAND_TEXT) {
        if (spec->operand == MC_OPERAND_SECONDS || spec->operand == MC_OPERAND_DAYS) {
            title += " · " + _TSTR(spec->operand == MC_OPERAND_SECONDS ? "smart_seconds" : "smart_days");
        }
        title += " (" + std::to_string(spec->minimum) + "–" + std::to_string(spec->maximum) + ")";
    }
    this->Prompt(title, initial, apply);
}
