#include <stdafx.h>
#include "SmartPlaylistOverlay.h"
#include <app/util/Hotkeys.h>
#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/Screen.h>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;

namespace {
    constexpr int previewDelayMs = 300;
    constexpr int editorWidth = 96;
    constexpr int editorHeight = 18;
    constexpr int minimumHeight = 11;
    constexpr int minimumWidth = 32;

    bool tooSmall() {
        return Screen::GetWidth() < minimumWidth || Screen::GetHeight() < minimumHeight;
    }

    bool samePredicate(const api::Predicate& lhs, const api::Predicate& rhs) {
        return lhs.op == rhs.op && lhs.field == rhs.field && lhs.text == rhs.text && lhs.number == rhs.number &&
            std::equal(
                lhs.children.begin(), lhs.children.end(), rhs.children.begin(), rhs.children.end(), samePredicate);
    }

    /* without a matching schema the shared draft cannot infer a leaf's operand.
    keep its raw value visible in the read-only view. */
    void showSavedValues(smart::Rule& rule, const api::Predicate& saved) {
        const auto* node = &saved;
        for (unsigned i = 0; i < rule.negations; ++i) {
            node = &node->children.front();
        }
        if (!node->field.empty() && node->op != MC_PRED_IS_MISSING && rule.value.empty()) {
            rule.value = node->text.empty() ? std::to_string(node->number) : node->text;
        }
        for (size_t i = 0; i < rule.children.size(); ++i) {
            showSavedValues(*rule.children[i], node->children[i]);
        }
    }

    std::string validationMessage(const wchar_t* key) {
        std::wstring ascii(key);
        return _TSTR(std::string(ascii.begin(), ascii.end()));
    }
}

SmartPlaylistOverlay::SmartPlaylistOverlay(api::Context& context, api::Library library, int64_t id)
: context(context)
, library(std::move(library))
, id(id) {
    this->adapter = std::make_shared<SimpleScrollAdapter>();
    this->adapter->SetSelectable(true);
    this->list = std::make_shared<ListWindow>(this->adapter);
    this->list->SetFocusOrder(0);
    this->list->EntryActivated.connect(this, &SmartPlaylistOverlay::OnActivated);
    this->status = std::make_shared<TextLabel>();
    this->list->SetDecorator([this](ListWindow*) { this->UpdateStatusRow(); });
    this->shortcuts = std::make_shared<ShortcutsWindow>();
    this->shortcuts->SetAlignment(text::AlignCenter);
    this->shortcuts->SetChangedCallback([this](const std::string& key) {
        if (key == "ENTER") {
            this->list->KeyPress("KEY_ENTER");
        }
        else if (key == Hotkeys::Label(Hotkeys::BrowsePlaylistActions)) {
            this->KeyPress(Hotkeys::Get(Hotkeys::BrowsePlaylistActions));
        }
        else if (key == Hotkeys::Label(Hotkeys::BrowsePlaylistsSave)) {
            this->KeyPress(Hotkeys::Get(Hotkeys::BrowsePlaylistsSave));
        }
        else {
            this->KeyPress(key);
        }
    });
    style(*this->list);
    style(*this->status);
    this->status->SetBold(true);
    this->AddWindow(this->list);
    this->AddWindow(this->status);
    this->AddWindow(this->shortcuts);
    this->connection = context.RegisterLibraryListener([this](const mc_library_event& event) {
        if (event.type == MC_LIBRARY_CHANGED) {
            this->Reconnect();
        }
    });
    /* a notification can arrive while a rule prompt is open. warn the user and
    keep the draft and its revision until they explicitly reload. */
    this->playlists = this->library.RegisterPlaylistListener(context, [this](const mc_playlist_event& event) {
        if (this->connected && event.type <= MC_PLAYLIST_DELETED && this->id && event.payload.playlist_id == this->id &&
            !this->saving && this->revision)
        {
            this->changedElsewhere = true;
            this->SetStatus(_TSTR("smart_external"));
        }
    });
}

SmartPlaylistOverlay::~SmartPlaylistOverlay() {
    /* detaching the focused list can redraw it after the status label is gone. */
    this->list->SetDecorator({});
    this->Stop();
}

void SmartPlaylistOverlay::ShowEditor(api::Context& context, int64_t id) {
    if (auto library = context.GetLibrary()) {
        auto editor = std::make_shared<SmartPlaylistOverlay>(context, std::move(*library), id);
        App::Overlays().Push(editor);
        editor->Load(true);
    }
}

void SmartPlaylistOverlay::Layout() {
    const auto width = std::max(1, std::min(Screen::GetWidth() - 2, editorWidth));
    const auto height = std::max(1, std::min(Screen::GetHeight() - 2, editorHeight));
    this->MoveAndResize((Screen::GetWidth() - width) / 2, (Screen::GetHeight() - height) / 2, width, height);

    const auto cx = std::max(1, this->GetContentWidth() - 2);
    const auto cy = this->GetContentHeight();
    /* leave a blank row above the shortcuts, including when validation fails. */
    const auto statusRow = std::max(0, cy - 3);
    this->list->MoveAndResize(1, 0, cx, std::max(1, statusRow));
    /* child prompts hide the list. scroll once its curses window is visible again. */
    const auto selected = this->list->GetSelectedIndex();
    if (selected != ListWindow::NO_SELECTION && !this->list->IsEntryVisible(selected)) {
        this->list->ScrollTo(selected);
    }
    this->status->MoveAndResize(1, statusRow, cx, 1);
    this->shortcuts->MoveAndResize(0, std::max(0, cy - 1), this->GetContentWidth(), 1);
    this->UpdateShortcuts();
}

void SmartPlaylistOverlay::UpdateShortcuts() {
    this->shortcuts->RemoveAll();
    if (this->saving) {
        return;
    }

    if (this->saveAfterCount) {
        this->shortcuts->AddShortcut("ESC", _TSTR("button_cancel"));
        return;
    }
    const auto actions = Hotkeys::Label(Hotkeys::BrowsePlaylistActions);
    const auto save = Hotkeys::Label(Hotkeys::BrowsePlaylistsSave);
    const bool edit = this->CanEdit();
    const bool canSave = this->CanSave();
    const auto width = static_cast<size_t>(std::max(0, this->GetContentWidth()));
    /* reserve room for the actions menu first. it still offers the commands
    whose shortcuts disappear on narrow terminals. */
    const auto required = ShortcutsWindow::ShortcutWidth(actions, _TSTR("smart_actions")) +
        ShortcutsWindow::ShortcutWidth("ESC", _TSTR("button_close")) +
        (canSave ? ShortcutsWindow::ShortcutWidth(save, _TSTR("button_save")) : 0);
    const auto editing = ShortcutsWindow::ShortcutWidth("ENTER", _TSTR("smart_change")) +
        ShortcutsWindow::ShortcutWidth("+", _TSTR("smart_add"));
    const auto rules = ShortcutsWindow::ShortcutWidth("!", _TSTR("smart_not")) +
        ShortcutsWindow::ShortcutWidth("-", _TSTR("smart_remove"));

    if (edit && width >= required + editing) {
        this->shortcuts->AddShortcut("ENTER", _TSTR("smart_change"));
        this->shortcuts->AddShortcut("+", _TSTR("smart_add"));
        if (width >= required + editing + rules) {
            this->shortcuts->AddShortcut("!", _TSTR("smart_not"));
            this->shortcuts->AddShortcut("-", _TSTR("smart_remove"));
        }
    }
    this->shortcuts->AddShortcut(actions, _TSTR("smart_actions"));
    this->shortcuts->AddShortcut("ESC", _TSTR("button_close"));
    if (canSave) {
        this->shortcuts->AddShortcut(save, _TSTR("button_save"));
    }
}

void SmartPlaylistOverlay::SetStatus(const std::string& text) {
    auto title = _TSTR(this->Writable() ? "smart_edit" : "smart_view");
    if (this->matchCount) {
        const auto count = *this->matchCount;
        title += " (" + u8fmt(_TSTR(count == 1 ? "smart_match_one" : "smart_matches"), count) + ")";
    }
    if (title != this->GetFrameTitle()) {
        this->SetFrameTitle(title);
    }
    this->statusMessage = text;
    this->UpdateStatusRow();
    this->UpdateShortcuts();
}

void SmartPlaylistOverlay::UpdateStatusRow() {
    /* keep the root mode visible when scrolling through a long group. */
    const auto first = this->list->GetScrollPosition().firstVisibleEntryIndex;
    if (this->statusMessage.empty() && this->draft.root && this->draft.root->Group() &&
        first > static_cast<size_t>(Item::Rule))
    {
        this->status->SetText(this->Describe(*this->draft.root));
    }
    else {
        this->status->SetText(this->statusMessage);
    }
}

void SmartPlaylistOverlay::CancelRead() {
    /* a reply may already be queued for dispatch. invalidate it before cancelling
    so an old count cannot update the title or trigger a save for a newer draft. */
    this->reads.Invalidate();
    this->Remove(CountMatches);
    this->matchCount.reset();
    this->saveAfterCount = false;
    if (this->pending) {
        this->context.Cancel(std::exchange(this->pending, 0));
    }
}

void SmartPlaylistOverlay::Stop() {
    this->connection.UnregisterListener();
    this->playlists.UnregisterListener();
    this->prompts.Invalidate();
    this->writes.Invalidate();
    this->CancelRead();
}

void SmartPlaylistOverlay::Close() {
    /* a child dialog can dismiss the editor while the stack owns its last reference. */
    const auto keepAlive = this->shared_from_this();
    this->Dismiss();
}

void SmartPlaylistOverlay::OnDismissed() {
    this->Stop();
}

bool SmartPlaylistOverlay::Writable() const {
    constexpr auto required =
        MC_LIBRARY_CAPABILITY_WRITE | MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS | MC_LIBRARY_CAPABILITY_TRACK_PREDICATES;
    return this->connected && (this->library.GetStatus().capabilities & required) == required;
}

bool SmartPlaylistOverlay::CanEdit() const {
    return this->ready && !this->saving && !this->unsupported && !this->unknown && this->Writable();
}

bool SmartPlaylistOverlay::CanSave() {
    return this->CanEdit() && !this->name.empty() && !this->stale &&
        (this->matchCount || this->pending || this->MessageQueue().Contains(this, CountMatches));
}

void SmartPlaylistOverlay::Reconnect() {
    /* the editor survives a library switch. a prompt can still hold a pointer
    to a rule from the previous library, so retire its callbacks before removal. */
    this->prompts.Invalidate();
    if (auto prompt = this->child.lock()) {
        App::Overlays().Remove(prompt);
    }
    this->CancelRead();
    this->ready = false;
    this->connected = false;
    this->SetStatus(_TSTR("smart_offline"));
    try {
        auto current = this->context.GetLibrary();
        if (current && current->GetStatus().state == MC_LIBRARY_CONNECTED) {
            /* a database switch retires the original handle even if its UUID later returns. */
            if (!this->library.SameLibrary(*current)) {
                this->SetStatus(_TSTR("smart_different_library"));
                return;
            }
            this->connected = true;
            if (!this->saving) {
                this->ResolveWrite();
            }
        }
    }
    catch (const api::Error& error) {
        this->Fail(error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::Load(bool reload) {
    if (!this->connected || this->saving) {
        return;
    }
    this->ready = false;
    this->CancelRead();
    this->SetStatus(_TSTR("playlist_loading"));
    try {
        /* the saved owner determines which schema to request. on refresh we
        already have an owner, possibly edited, and must keep the original revision. */
        if (this->id && (reload || !this->revision)) {
            this->pending = this->library.ReadSmartPlaylistDefinition(this->context, this->id,
                this->reads.Wrap([this](mc_result status, api::SmartPlaylistDefinition saved, std::string_view error) {
                    this->pending = 0;
                    if (status != MC_OK) {
                        this->Fail(status, error);
                        return;
                    }
                    this->revision = saved.revision;
                    this->name = std::move(saved.entry.name);
                    this->owner.ownership = saved.entry.sourceId ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL;
                    this->owner.source_id = saved.entry.sourceId.value_or(0);
                    this->original = std::move(saved.query);
                    this->changedElsewhere = this->dirty = this->stale = this->unknown = false;
                    this->ReadSources();
                }));
        }
        else {
            this->ReadSources();
        }
    }
    catch (const api::Error& error) {
        this->Fail(error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::ReadSources() {
    try {
        this->pending = this->library.ListSources(this->context,
            this->reads.Wrap([this](mc_result status, std::vector<api::SourceEntry> sources, std::string_view error) {
                this->pending = 0;
                if (status != MC_OK) {
                    this->Fail(status, error);
                    return;
                }
                this->sources = std::move(sources);
                this->ReadSchema();
            }));
    }
    catch (const api::Error& error) {
        this->Fail(error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::ReadSchema() {
    this->CancelRead();
    this->ready = false;
    this->SetStatus(_TSTR("playlist_loading"));
    try {
        if (!(this->library.GetStatus().capabilities & MC_LIBRARY_CAPABILITY_TRACK_PREDICATES)) {
            this->ApplySchema({});
            return;
        }
        this->pending = this->library.GetTrackPredicateQuerySchema(this->context, &this->owner,
            this->reads.Wrap([this](mc_result status, api::TrackPredicateQuerySchema schema, std::string_view error) {
                this->pending = 0;
                if (status == MC_OK || status == MC_ERROR_UNSUPPORTED) {
                    this->ApplySchema(std::move(schema));
                }
                else {
                    this->Fail(status, error);
                }
            }));
    }
    catch (const api::Error& error) {
        this->Fail(error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::ApplySchema(api::TrackPredicateQuerySchema schema) {
    const bool creating = !this->draft.root && !this->id;
    this->schema = std::move(schema);
    this->unsupported = this->schema.fields.empty() || this->schema.orders.empty();

    if (this->original) {
        /* loading replaces the rule tree. discard pointers into the previous one. */
        this->collapsed.clear();
        this->invalid = nullptr;
        this->draft.Load(*this->original, this->schema);

        /* a valid draft can still lose an operand the schema cannot describe.
        require an exact round trip before allowing edits. keep the saved query
        for another attempt if the schema changes. */
        api::TrackPredicateQuery check;
        if (this->unsupported || this->draft.Build(this->schema, check, this->invalid) ||
            !samePredicate(check.predicate, this->original->predicate))
        {
            this->unsupported = true;
            showSavedValues(*this->draft.root, this->original->predicate);
        }
        else {
            this->original.reset();
        }
    }
    else if (creating && !this->unsupported) {
        api::TrackPredicateQuery initial;
        initial.predicate = api::Predicate::MatchAll();
        initial.order = this->schema.orders.front();
        this->draft.Load(initial, this->schema);
    }

    this->ready = this->draft.root != nullptr;
    if (this->ready) {
        this->RefreshRows();
    }
    if (this->unsupported) {
        this->SetStatus(_TSTR("smart_unsupported"));
        return;
    }
    this->Validate(true);
    if (creating && this->Writable() && !tooSmall()) {
        this->Edit({ .item = Item::Name });
    }
}

void SmartPlaylistOverlay::Validate(bool immediate) {
    this->CancelRead();
    /* report malformed input as soon as the prompt closes. only the library
    query needs to wait for a pause between edits. */
    api::TrackPredicateQuery query;
    if (const auto* key = this->draft.Build(this->schema, query, this->invalid)) {
        this->SetStatus(validationMessage(key));
        return;
    }
    this->Debounce(CountMatches, 0, 0, immediate ? 0 : previewDelayMs);
    this->SetStatus(_TSTR("smart_counting"));
}

void SmartPlaylistOverlay::ProcessMessage(runtime::IMessage& message) {
    if (message.Type() == CountMatches) {
        if (this->ready && !this->saving) {
            this->Count();
        }
    }
    else {
        OverlayBase::ProcessMessage(message);
    }
}

void SmartPlaylistOverlay::Count() {
    api::TrackPredicateQuery query;
    if (this->draft.Build(this->schema, query, this->invalid)) {
        return;
    }
    try {
        this->pending = this->library.OpenTrackPredicateQuery(this->context, &this->owner, query,
            this->reads.Wrap(
                [this](mc_result status, api::TrackList result, std::string_view error) {
                    this->pending = 0;
                    if (status != MC_OK) {
                        this->Fail(status, error);
                        return;
                    }
                    /* the result already includes the draft limit. take its size
                    and let the snapshot go without disturbing the browser. */
                    this->matchCount = result.Size();
                    if (std::exchange(this->saveAfterCount, false)) {
                        this->Save();
                        return;
                    }
                    std::string text;
                    if (this->name.empty()) {
                        text = _TSTR("smart_need_name");
                    }
                    if (this->stale || this->changedElsewhere) {
                        text = _TSTR(this->stale ? "smart_stale" : "smart_external");
                    }
                    if (this->unknown) {
                        text = _TSTR("smart_unknown");
                    }
                    this->SetStatus(text);
                }));
    }
    catch (const api::Error& error) {
        this->Fail(error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::Fail(mc_result status, std::string_view diagnostic) {
    this->saveAfterCount = false;
    if (status == MC_ERROR_STALE_SNAPSHOT) {
        this->stale = true;
        this->SetStatus(_TSTR("smart_stale"));
    }
    else if (status == MC_ERROR_REQUEST_TOO_LARGE) {
        this->SetStatus(_TSTR("smart_too_large"));
    }
    else {
        this->SetStatus(api::Error(status, diagnostic).what());
    }
}

void SmartPlaylistOverlay::Save() {
    if (!this->CanEdit() || this->stale) {
        return;
    }
    api::TrackPredicateQuery query;
    if (this->name.empty() || this->draft.Build(this->schema, query, this->invalid)) {
        this->FocusProblem();
        return;
    }
    if (!this->matchCount) {
        /* bind the save to this preview. `CancelRead()` also cancels the deferred save. */
        if (this->CanSave()) {
            this->saveAfterCount = true;
            this->SetStatus(_TSTR("smart_wait_for_count"));
        }
        return;
    }
    this->saving = true;
    this->SetStatus(_TSTR("smart_saving"));
    const mc_playlist_create_options options {
        .name = this->name.c_str(),
        .ownership = this->owner.ownership,
        .source_id = this->owner.source_id,
    };
    try {
        auto done = this->writes.Begin([this](mc_result status, int64_t id, std::string_view error) {
            this->saving = false;
            if (status == MC_OK) {
                if (this->connected) {
                    this->MessageQueue().Broadcast(std::make_shared<PlaylistSaved>(std::move(this->library), id));
                }
                this->Close();
            }
            else if (status == MC_ERROR_OUTCOME_UNKNOWN) {
                this->unknown = true;
                this->ResolveWrite();
            }
            else {
                this->Fail(this->id && status == MC_ERROR_NOT_FOUND ? MC_ERROR_STALE_SNAPSHOT : status, error);
            }
        });
        if (this->id) {
            this->library.UpdateSmartPlaylist(
                this->context, this->id, this->revision, options, query, std::move(done));
        }
        else {
            this->library.CreateSmartPlaylist(this->context, options, query, std::move(done));
        }
    }
    catch (const api::Error& error) {
        this->saving = false;
        this->Fail(
            this->id && error.Result() == MC_ERROR_NOT_FOUND ? MC_ERROR_STALE_SNAPSHOT : error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::ResolveWrite() {
    if (!this->connected) {
        this->SetStatus(_TSTR("smart_offline"));
        return;
    }
    this->CancelRead();
    this->ready = false;
    try {
        if (this->id && this->revision) {
            /* a lost reply can mean the update succeeded. compare revisions
            without adopting the server's newer revision for our local edits. */
            this->pending = this->library.ReadSmartPlaylistDefinition(this->context, this->id,
                this->reads.Wrap([this](mc_result status, api::SmartPlaylistDefinition saved, std::string_view error) {
                    this->pending = 0;
                    if (status != MC_OK && status != MC_ERROR_NOT_FOUND) {
                        this->Fail(status, error);
                        return;
                    }
                    this->stale = status == MC_ERROR_NOT_FOUND || saved.revision != this->revision;
                    this->unknown = false;
                    this->Load(false);
                }));
        }
        else if (this->unknown) {
            /* a create with a lost reply has no known ID. names can repeat, so
            show a possible match without claiming it or retrying the create. */
            this->pending = this->library.ListPlaylists(this->context,
                this->reads.Wrap([this](mc_result status, std::vector<api::PlaylistEntry> entries,
                                     std::string_view error) {
                    this->pending = 0;
                    if (status != MC_OK) {
                        this->Fail(status, error);
                        return;
                    }
                    const auto match = std::find_if(entries.begin(), entries.end(), [this](const auto& entry) {
                        const auto owner = this->owner.ownership == MC_PLAYLIST_GLOBAL
                            ? std::nullopt
                            : std::optional(this->owner.source_id);
                        return entry.kind == MC_PLAYLIST_SMART && entry.name == this->name && entry.sourceId == owner;
                    });
                    this->ready = true;
                    this->SetStatus(
                        _TSTR("smart_unknown") + (match == entries.end() ? "" : " #" + std::to_string(match->id)));
                }));
        }
        else {
            this->Load(false);
        }
    }
    catch (const api::Error& error) {
        this->Fail(error.Result(), error.what());
    }
}

void SmartPlaylistOverlay::Refresh() {
    if (this->unknown) {
        this->ResolveWrite();
    }
    else {
        this->Load(false);
    }
}

void SmartPlaylistOverlay::Cancel() {
    if (this->dirty) {
        this->Confirm(_TSTR("smart_confirm_discard"), [this] {
            this->Close();
        });
    }
    else {
        this->Close();
    }
}

bool SmartPlaylistOverlay::KeyPress(const std::string& key) {
    if (this->saving) {
        return true;
    }
    if (this->saveAfterCount) {
        if (key == "^[" || key == "ESC") {
            this->saveAfterCount = false;
            this->SetStatus(_TSTR("smart_counting"));
        }
        return true;
    }
    if (key == "^[" || key == "ESC") {
        this->Cancel();
        return true;
    }
    if (tooSmall()) {
        return true;
    }
    if (Hotkeys::Is(Hotkeys::ViewRefresh, key)) {
        this->Refresh();
        return true;
    }
    const auto index = this->list->GetSelectedIndex();
    if (Hotkeys::Is(Hotkeys::BrowsePlaylistActions, key)) {
        this->Actions(index < this->rows.size() ? this->rows[index] : Row { .item = Item::Name });
        return true;
    }
    if (index >= this->rows.size()) {
        return true;
    }
    const auto row = this->rows[index];
    if (Hotkeys::Is(Hotkeys::BrowsePlaylistsSave, key)) {
        this->Save();
    }
    else if (row.rule && Hotkeys::Is(Hotkeys::Left, key)) {
        if (row.rule->Group() && !this->collapsed.contains(row.rule)) {
            this->collapsed.insert(row.rule);
            this->RefreshRows(row.rule);
        }
        else if (row.parent) {
            this->RefreshRows(row.parent);
        }
    }
    else if (row.rule && row.rule->Group() && Hotkeys::Is(Hotkeys::Right, key)) {
        this->collapsed.erase(row.rule);
        this->RefreshRows(row.rule);
    }
    else if (key == "+" && this->CanEdit()) {
        this->AddRule(row);
    }
    else if (key == "-" && this->CanEdit()) {
        this->RemoveRule(row);
    }
    else if (key == "!" && this->CanEdit()) {
        this->Negate(row);
    }
    else {
        return OverlayBase::KeyPress(key);
    }
    return true;
}
