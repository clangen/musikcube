#pragma once

#include <app/model/SmartPlaylistRules.h>
#include <app/util/AsyncCallbackScope.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <app/util/Messages.h>
#include <cursespp/ShortcutsWindow.h>
#include <cursespp/TextLabel.h>
#include <set>

namespace musik { namespace cube {
    class PlaylistMenu;

    class PlaylistSaved final : public core::runtime::Message {
    public:
        PlaylistSaved(core::api::Library library, int64_t id)
        : Message(nullptr, message::JumpToPlaylist, id, 0)
        , library(std::move(library)) {}

        const core::api::Library library;
    };

    class SmartPlaylistOverlay : public cursespp::OverlayBase, public sigslot::has_slots<> {
    public:
        /* implemented by SmartPlaylistOverlay.cpp */
        SmartPlaylistOverlay(core::api::Context& context, core::api::Library library, int64_t id);
        ~SmartPlaylistOverlay() override;

        static void ShowEditor(core::api::Context& context, int64_t id);
        void Layout() override;
        void ProcessMessage(core::runtime::IMessage& message) override;
        bool KeyPress(const std::string& key) override;

    protected:
        /* implemented by SmartPlaylistOverlay.cpp */
        void OnDismissed() override;

    private:
        enum MessageType { CountMatches = 1200 };
        /* these values double as indices for the fixed rows above the rule tree. */
        enum class Item { Name, Owner, Order, Limit, Rule };

        /* rule rows borrow their nodes from the draft. rebuild the visible
        rows whenever an edit changes the tree or a group is folded. */
        struct Row {
            Item item;
            smart::Rule* rule = nullptr;
            smart::Rule* parent = nullptr;
        };
        using Input = std::function<void(std::string)>;
        using RuleEdit = std::function<void(smart::Rule)>;

        /* implemented by SmartPlaylistOverlay.cpp */
        void UpdateShortcuts();
        void SetStatus(const std::string& text);
        void UpdateStatusRow();
        void CancelRead();
        void Stop();
        void Close();
        bool Writable() const;
        bool CanEdit() const;
        bool CanSave();
        void Reconnect();
        void Load(bool reload);
        void ReadSources();
        void ReadSchema();
        void ApplySchema(core::api::TrackPredicateQuerySchema schema);
        void Validate(bool immediate);
        void Count();
        void Fail(mc_result status, std::string_view diagnostic);
        void Save();
        void ResolveWrite();
        void Refresh();
        void Cancel();

        /* implemented by SmartRuleRows.cpp */
        void ShowMenu(PlaylistMenu& menu, const std::string& title, size_t selected = 0);
        void Prompt(const std::string& title, const std::string& value, Input accept);
        void Confirm(const std::string& question, std::function<void()> accept);
        std::string OwnerName() const;
        std::string Describe(const smart::Rule& rule) const;
        void AddRow(Row row, const std::string& text);
        void AddRules(smart::Rule& rule, smart::Rule* parent, size_t depth);
        void RefreshRows(const smart::Rule* focus = nullptr);
        void FocusProblem();
        void Changed(smart::Rule* focus = nullptr);
        void Actions(Row row);
        void OnActivated(cursespp::ListWindow*, size_t index);
        void Edit(Row row);
        void AddRule(Row row);
        void RemoveRule(Row row);
        void Negate(Row row);
        void PickField(RuleEdit accept, std::string filter = {});
        void PickTest(smart::Rule rule, RuleEdit accept);
        void PickValue(smart::Rule rule, RuleEdit accept);

        core::api::Context& context;
        core::api::Library library;
        bool connected = true;
        int64_t id;
        uint64_t revision = 0;
        std::string name;
        mc_playlist_owner owner {
            .ownership = MC_PLAYLIST_GLOBAL,
            .source_id = 0,
        };
        std::vector<core::api::SourceEntry> sources;
        core::api::TrackPredicateQuerySchema schema;
        std::optional<core::api::TrackPredicateQuery> original;
        smart::Draft draft;
        const smart::Rule* invalid = nullptr;
        std::set<const smart::Rule*> collapsed;
        std::vector<Row> rows;
        std::shared_ptr<cursespp::SimpleScrollAdapter> adapter;
        std::shared_ptr<cursespp::ListWindow> list;
        std::shared_ptr<cursespp::TextLabel> status;
        std::string statusMessage;
        std::shared_ptr<cursespp::ShortcutsWindow> shortcuts;
        std::weak_ptr<cursespp::ILayout> child;
        core::api::Listener connection, playlists;

        /* replacing a preview must leave an open prompt usable. a write can
        still report its outcome after a disconnect invalidates both. */
        AsyncCallbackScope reads, prompts, writes;
        mc_request_id pending = 0;
        bool dirty = false;
        bool ready = false;
        std::optional<size_t> matchCount;
        bool saveAfterCount = false;
        bool saving = false;
        bool stale = false;
        bool unknown = false;
        bool unsupported = false;
        bool changedElsewhere = false;
    };
} }
