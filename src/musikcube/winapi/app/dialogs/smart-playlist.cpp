#include "smart-playlist.h"
#include "dialog-layout.h"
#include "shared/layout/measure.h"
#include "smart-rule-rows.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include "shared/layout/window-placement.h"
#include "shared/text/encoding.h"
#include "shared/theme/caption-theme.h"
#include <commctrl.h>
#include <algorithm>

namespace {
    namespace api = musik::core::api;
    using smart::Rule;

    std::wstring OrderName(mc_track_search_order order) {
        static const wchar_t* labels[] = { L"album", L"title", L"artist", L"smart_first_added", L"smart_last_added",
            L"smart_first_updated", L"smart_last_updated", L"smart_first_played", L"smart_last_played",
            L"smart_first_rating", L"smart_last_rating", L"smart_first_count", L"smart_last_count", L"genre",
            L"duration" };
        return size_t(order) < std::size(labels) ? Localize(labels[order]) : std::to_wstring(order);
    }

    class Editor : private smart::DialogControls, public std::enable_shared_from_this<Editor> {
    public:
        Editor(api::Context& context, api::Library library, std::vector<std::pair<int32_t, std::wstring>> sources,
            int64_t id, std::optional<int32_t> source, std::function<bool()> current)
        : context(context)
        , library(std::move(library))
        , sources(std::move(sources))
        , id(id)
        , source(source)
        , current(std::move(current)) {}

        static INT_PTR CALLBACK Proc(HWND dialog, UINT message, WPARAM w, LPARAM l);
        SavedPlaylist saved;

    private:
        static constexpr UINT ResizeRows = WM_APP + 1;
        static constexpr UINT_PTR CountTimer = 1;
        static constexpr UINT_PTR LoadingTimer = 2;
        static constexpr UINT ShowLoadingAfterMs = 200;
        static constexpr UINT CountDelayMs = 300;

        mc_playlist_owner Owner() const {
            return { source ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL, source.value_or(0) };
        }

        void Initialize();
        void Present();
        void Load(bool refreshFields = false);
        void LoadSchema();
        void Bind();
        void Validate();
        void Changed();
        void CountMatches();
        void Save();
        void Command(int control, int code, HWND input);
        void Failed(mc_result status, std::string_view diagnostic);
        void Cancel();
        void SetEditable(bool ready);

        // One outstanding operation at a time. Dispatch can outlive the modal
        // dialog and a cancelled completion can arrive after the next draft.
        template<class F> auto Completion(F done) {
            return [weak = weak_from_this(), version = generation, done = std::move(done)](
                       mc_result status, auto value, std::string_view diagnostic) {
                auto self = weak.lock();
                if (!self || !self->window || version != self->generation) {
                    return;
                }
                self->pending = 0;
                if (!self->current() || status != MC_OK) {
                    self->Failed(status, diagnostic);
                    return;
                }
                try {
                    done(std::move(value));
                }
                catch (const api::Error& error) {
                    self->Failed(error.Result(), error.what());
                }
            };
        }

        api::Context& context;
        api::Library library;
        std::vector<std::pair<int32_t, std::wstring>> sources;
        int64_t id;
        std::optional<int32_t> source;
        std::function<bool()> current;
        smart::RuleRows rows;
        uint64_t generation = 0, revision = 0;
        mc_request_id pending = 0;
        bool presented = false;
        bool binding = false, editable = false, writing = false, valid = false, reloadDefinition = false;
        api::TrackPredicateQuerySchema schema;
        api::TrackPredicateQuery query;
        smart::Draft draft;
    };

    void Editor::Initialize() {
        LocalizeDialog(window);
        DialogLayout::SmartPlaylist(window, Localize(L"smart_refresh"));
        rows.Initialize(window);
        wtl::ApplyCaptionTheme(window);
        wtl::CenterDialog(window);
        // A local query normally finishes before the loading dialog would
        // be useful. Keep Cancel available if a remote request takes longer.
        if (!SetTimer(window, LoadingTimer, ShowLoadingAfterMs, nullptr)) {
            Present();
        }
        Load();
    }

    void Editor::Present() {
        if (!presented) {
            presented = true;
            KillTimer(window, LoadingTimer);
            wtl::CenterDialog(window);
            ShowWindow(window, SW_SHOW);
        }
    }

    void Editor::SetEditable(bool ready) {
        editable = ready;
        Enable(IDC_RULES, ready);
        Enable(IDC_ORDER, ready);
        Enable(IDC_LIMIT, ready);
        Enable(IDC_OWNER, ready || (!writing && !id));
        Enable(IDC_NAME, ready || (!writing && !id));
        Enable(IDC_MAX_TRACKS, ready && draft.limited);
        Enable(IDOK, ready && valid && !Text(IDC_NAME).empty());
        Enable(IDCANCEL, !writing);
        Show(IDC_RELOAD, ready);
        Set(IDC_RELOAD, Localize(ready ? L"smart_refresh" : L"smart_reload"));
    }

    void Editor::Cancel() {
        ++generation;
        KillTimer(window, CountTimer);
        if (pending) {
            context.Cancel(std::exchange(pending, 0));
        }
    }

    void Editor::Failed(mc_result status, std::string_view diagnostic) {
        const bool wasWriting = std::exchange(writing, false);
        const bool stale = wasWriting && status == MC_ERROR_STALE_SNAPSHOT;
        const bool unknown = status == MC_ERROR_OUTCOME_UNKNOWN;
        const bool replaced = !current();
        if (status == MC_ERROR_REQUEST_TOO_LARGE) {
            valid = false;
            Enable(IDOK, false);
        }
        if (stale) {
            reloadDefinition = true;
        }
        if (wasWriting || replaced) {
            SetEditable(!replaced && !unknown && !stale);
        }
        Show(IDC_RELOAD, !replaced && !unknown);
        if (replaced || unknown) {
            Enable(IDC_OWNER, false);
            Enable(IDC_NAME, false);
        }
        auto message = replaced                    ? Localize(L"smart_changed")
            : unknown                              ? Localize(L"smart_unknown")
            : stale                                ? Localize(L"smart_stale")
            : status == MC_ERROR_REQUEST_TOO_LARGE ? Localize(L"smart_too_large")
            : diagnostic.empty()                   ? wtl::Wide(api::Error(status).what())
                                                   : wtl::Wide(diagnostic);
        DialogLayout::Message(window, message, IDC_MESSAGE);
        Present();
    }

    void Editor::Load(bool refreshFields) {
        Cancel();
        SetEditable(false);
        DialogLayout::Message(window, Localize(L"smart_loading"), IDC_MESSAGE);
        // A refresh discovers newly indexed tags without replacing unsaved rules.
        reloadDefinition = id && !refreshFields;
        if (!reloadDefinition) {
            LoadSchema();
            return;
        }

        pending =
            library.ReadSmartPlaylistDefinition(context, id, Completion([this](api::SmartPlaylistDefinition result) {
                revision = result.revision;
                source = result.entry.sourceId;
                Set(IDC_NAME, wtl::Wide(result.entry.name));
                query = std::move(result.query);
                LoadSchema();
            }));
    }

    void Editor::LoadSchema() {
        {
            wtl::ComboBoxUpdate owners(Control(IDC_OWNER));
            owners.Add(Localize(L"smart_global"), -1, !source);

            bool found = false;
            for (const auto& [key, name] : sources) {
                owners.Add(name, key, source == key);
                found |= source == key;
            }
            if (source && !found) {
                owners.Add(Localize(L"smart_source") + L" " + std::to_wstring(*source), *source, true);
            }
        }

        wtl::FitComboDropDown(Control(IDC_OWNER));
        auto owner = Owner();
        pending = library.GetTrackPredicateQuerySchema(
            context, &owner, Completion([this](api::TrackPredicateQuerySchema result) {
                schema = std::move(result);
                if (schema.orders.empty() || schema.fields.empty()) {
                    Failed(MC_ERROR_UNSUPPORTED, {});
                    return;
                }
                Bind();
            }));
    }

    void Editor::Bind() {
        // The loading state may already be visible. Defer native paints
        // until layout, validation and enabling controls have finished.
        wtl::ScopedRedrawPause pause(window);
        binding = true;
        if (reloadDefinition) {
            draft.Load(query, schema);
        }
        else if (!draft.root) {
            draft.Add(nullptr, false, schema);
            draft.order = schema.orders.front();
        }

        {
            wtl::ComboBoxUpdate orders(Control(IDC_ORDER));
            for (auto order : schema.orders) {
                orders.Add(OrderName(order), order, draft.order == order);
            }
        }

        wtl::FitComboDropDown(Control(IDC_ORDER));
        CheckDlgButton(window, IDC_LIMIT, draft.limited);
        Set(IDC_MAX_TRACKS, wtl::Wide(draft.limit));
        rows.Populate(draft, schema);
        binding = false;

        Validate();
        if (reloadDefinition && !valid) {
            DialogLayout::Message(window, Localize(L"smart_unsupported"), IDC_MESSAGE);
            Present();
            return;
        }

        SetEditable(true);
        Present();

        // The whole draft is ready after a load or refresh. Start the async
        // count now and reserve the typing delay for individual edits.
        if (valid) {
            CountMatches();
        }
    }

    void Editor::Changed() {
        Cancel();
        Validate();
        if (valid) {
            SetTimer(window, CountTimer, CountDelayMs, nullptr);
        }
    }

    void Editor::Validate() {
        const Rule* invalid = nullptr;
        auto error = draft.Build(schema, query, invalid);
        valid = !error;
        const bool named = !Text(IDC_NAME).empty();
        const bool promptName = !named && (valid || std::wstring_view(error) == L"smart_enter_value");
        rows.MarkInvalid(promptName ? nullptr : invalid);
        auto message = error ? Localize(error) : L"";
        if (error && std::wstring_view(error) == L"smart_limit_error") {
            message += std::to_wstring(INT32_MAX);
        }
        if (invalid) {
            if (auto test = schema.FindTest(invalid->field, invalid->op);
                test && test->operand == MC_OPERAND_UTC_SECONDS && std::wstring_view(error) == L"smart_bad_number")
            {
                message = Localize(L"smart_invalid_date");
            }
        }
        Enable(IDOK, valid && editable && named);
        if (valid) {
            DialogLayout::Message(window, Localize(L"smart_checking"), IDC_MESSAGE);
        }
        else {
            DialogLayout::Message(window, promptName ? Localize(L"smart_name_required") : message, IDC_MESSAGE);
        }
    }

    void Editor::CountMatches() {
        if (!current()) {
            Failed(MC_ERROR_STALE_SNAPSHOT, {});
            return;
        }

        // Use the playlist's owner even if the browser is filtered to a
        // different source. Size includes the limit and needs no tag reads.
        auto owner = Owner();
        pending = library.OpenTrackPredicateQuery(context, &owner, query, Completion([this](api::TrackList tracks) {
            auto count = tracks.Size();
            auto message =
                std::to_wstring(count) + L" " + Localize(count == 1 ? L"smart_match_one" : L"smart_match_many");
            if (Text(IDC_NAME).empty()) {
                message += L"  \u00b7  " + Localize(L"smart_name_required");
            }
            DialogLayout::Message(window, message, IDC_MESSAGE);
        }));
    }

    void Editor::Save() {
        auto name = Text(IDC_NAME);
        if (!editable || !valid || name.empty()) {
            return;
        }
        Cancel();
        if (!current()) {
            Failed(MC_ERROR_STALE_SNAPSHOT, {});
            return;
        }
        writing = true;
        SetEditable(false);
        DialogLayout::Message(window, Localize(L"smart_saving"), IDC_MESSAGE);
        auto complete = Completion([this](int64_t target) {
            saved = { target, source };
            EndDialog(window, IDOK);
        });
        auto owner = Owner();
        mc_playlist_create_options options { name.c_str(), owner.ownership, owner.source_id };
        if (id) {
            pending = library.UpdateSmartPlaylist(context, id, revision, options, query, complete);
        }
        else {
            pending = library.CreateSmartPlaylist(context, options, query, complete);
        }
    }

    void Editor::Command(int control, int code, HWND input) {
        if (binding || writing) {
            return;
        }
        if (control == IDCANCEL) {
            EndDialog(window, IDCANCEL);
            return;
        }
        if (control == IDC_RELOAD) {
            Load(editable || (id && !reloadDefinition));
            return;
        }
        if (control == IDC_OWNER && code == CBN_SELCHANGE && (editable || !id)) {
            int key = Choice(IDC_OWNER);
            source = key < 0 ? std::optional<int32_t>() : std::optional<int32_t>(key);
            // Discover tags for the new source without reloading the old
            // name, ownership and rules from the saved definition.
            Load(true);
            return;
        }
        if (!editable) {
            return;
        }
        if (control == IDOK) {
            Save();
            return;
        }
        if (control == IDC_ORDER && code == CBN_SELCHANGE) {
            draft.order = static_cast<mc_track_search_order>(Choice(control));
        }
        else if (control == IDC_LIMIT && code == BN_CLICKED) {
            draft.limited = IsDlgButtonChecked(window, control) == BST_CHECKED;
            Enable(IDC_MAX_TRACKS, draft.limited);
        }
        else if (control == IDC_MAX_TRACKS && code == EN_CHANGE) {
            draft.limit = Text(control);
        }
        else if (control == IDC_NAME && code == EN_CHANGE) {
            // Revalidate the prompt when the name becomes empty or nonempty.
            if (valid && IsWindowEnabled(Control(IDOK)) == !Text(IDC_NAME).empty()) {
                return;
            }
        }
        else if (control != IDC_RULES || code != EN_CHANGE || input != Control(IDC_RULES)) {
            return;
        }
        Changed();
    }

    INT_PTR CALLBACK Editor::Proc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Editor*>(GetWindowLongPtrW(dialog, DWLP_USER));
        try {
            if (message == WM_INITDIALOG) {
                self = reinterpret_cast<Editor*>(l);
                SetWindowLongPtrW(dialog, DWLP_USER, l);
                self->window = dialog;
                self->Initialize();
                return TRUE;
            }
            if (!self) {
                return FALSE;
            }
            if (message == WM_WINDOWPOSCHANGING && !self->presented) {
                // DialogBox tries to show the template as soon as initialization
                // returns. Wait until the final row count determines its height.
                reinterpret_cast<WINDOWPOS*>(l)->flags &= ~SWP_SHOWWINDOW;
            }
            else if (message == WM_DESTROY) {
                self->Cancel();
                self->window = nullptr;
                SetWindowLongPtrW(dialog, DWLP_USER, 0);
            }
            else if (message == WM_COMMAND) {
                self->Command(LOWORD(w), HIWORD(w), reinterpret_cast<HWND>(l));
                return TRUE;
            }
            else if (message == WM_TIMER && w == CountTimer) {
                KillTimer(dialog, CountTimer);
                if (self->editable && self->valid && !self->pending) {
                    self->CountMatches();
                }
                return TRUE;
            }
            else if (message == WM_TIMER && w == LoadingTimer) {
                self->Present();
                return TRUE;
            }
            else if (message == WM_MOUSEWHEEL && self->rows.Wheel(w, l)) {
                return TRUE;
            }
            else if (message == WM_DPICHANGED) {
                PostMessageW(dialog, ResizeRows, 0, 0);
            }
            else if (message == ResizeRows) {
                self->rows.Resize();
            }
        }
        catch (const api::Error& error) {
            self->Failed(error.Result(), error.what());
        }
        return FALSE;
    }
}

SavedPlaylist SmartPlaylistDialog(HWND parent, api::Context& context,
    std::vector<std::pair<int32_t, std::wstring>> sources, int64_t id, std::optional<int32_t> source,
    std::function<bool()> current) {
    auto library = context.GetLibrary();
    if (!library) {
        return {};
    }
    auto editor =
        std::make_shared<Editor>(context, std::move(*library), std::move(sources), id, source, std::move(current));
    auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SMART_PLAYLIST), parent, Editor::Proc,
        reinterpret_cast<LPARAM>(editor.get()));
    if (result == -1) {
        throw api::Error(MC_ERROR_IO);
    }
    return editor->saved;
}
