#include "app/dialogs/dialog-layout.h"
#include "resources/resources.h"
#include "shared/controls/dialog-input.h"
#include "shared/controls/list-view.h"
#include "shared/theme/caption-theme.h"
#include "shared/layout/window-placement.h"
#include "localization.h"
#include "server.h"
#include "shared/text/encoding.h"
#include <commctrl.h>
#include <algorithm>

namespace {
    std::wstring Trim(const std::wstring& text) {
        constexpr auto whitespace = L" \t\r\n";
        const auto first = text.find_first_not_of(whitespace);
        if (first == std::wstring::npos) {
            return {};
        }

        return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
    }

    // Store SDK values on each item so display order and translated labels
    // never determine the saved mode, encoder or bitrate.
    void AddChoice(HWND dialog, int control, const std::wstring& label, uint32_t value) {
        const auto index =
            SendDlgItemMessageW(dialog, control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        SendDlgItemMessageW(dialog, control, CB_SETITEMDATA, index, value);
    }

    bool SelectChoice(HWND dialog, int control, uint32_t value) {
        const int count = static_cast<int>(SendDlgItemMessageW(dialog, control, CB_GETCOUNT, 0, 0));
        for (int index = 0; index < count; ++index) {
            if (SendDlgItemMessageW(dialog, control, CB_GETITEMDATA, index, 0) == value) {
                SendDlgItemMessageW(dialog, control, CB_SETCURSEL, index, 0);
                return true;
            }
        }
        return false;
    }

    template<class T> void ReadChoice(HWND dialog, int control, T& value) {
        const auto index = SendDlgItemMessageW(dialog, control, CB_GETCURSEL, 0, 0);
        if (index != CB_ERR) {
            value = static_cast<T>(SendDlgItemMessageW(dialog, control, CB_GETITEMDATA, index, 0));
        }
    }

    // Editing a row and checking it are separate operations. All changes stay
    // in this copy until Apply, including changes made before switching rows.
    class Editor {
    public:
        Editor(const LibrarySettings& settings, LibraryId selected)
        : settings(settings)
        , original(settings.remotes)
        , selected(selected) {}

        static INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM w, LPARAM l) {
            if (message == WM_INITDIALOG) {
                auto* editor = reinterpret_cast<Editor*>(l);
                SetWindowLongPtrW(window, DWLP_USER, l);
                editor->Initialize(window);
                return !editor->original.empty();
            }

            auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, DWLP_USER));
            if (!editor) {
                return FALSE;
            }

            if (message == WM_NOTIFY) {
                auto* header = reinterpret_cast<NMHDR*>(l);
                if (header->idFrom != IDC_SERVER_LIST) {
                    return FALSE;
                }
                if (header->code == NM_CUSTOMDRAW) {
                    const auto result = wtl::ListView::DrawCheckList(*reinterpret_cast<NMCUSTOMDRAW*>(l));
                    SetWindowLongPtrW(window, DWLP_MSGRESULT, result);
                    return TRUE;
                }
                if (!editor->loading && header->code == LVN_ITEMCHANGED) {
                    editor->RowChanged(*reinterpret_cast<NMLISTVIEW*>(l));
                }
            }
            else if (!editor->loading && message == WM_COMMAND) {
                return editor->Command(LOWORD(w), HIWORD(w));
            }

            return FALSE;
        }

        LibrarySettings settings;

    private:
        void Initialize(HWND window) {
            dialog = window;
            list = GetDlgItem(dialog, IDC_SERVER_LIST);
            LocalizeDialog(dialog);
            wtl::ApplyCaptionTheme(dialog);
            SendDlgItemMessageW(dialog, IDC_SERVER_NAME, EM_SETCUEBANNER, FALSE,
                reinterpret_cast<LPARAM>(Localize(L"default_connection_name").c_str()));

            SendDlgItemMessageW(dialog, IDC_SERVER_PASSWORD, EM_SETCUEBANNER, FALSE,
                reinterpret_cast<LPARAM>(Localize(L"optional").c_str()));

            AddChoice(dialog, IDC_STREAMING_MODE, Localize(L"stream_original"), MC_REMOTE_TRANSCODE_ORIGINAL);
            AddChoice(dialog, IDC_STREAMING_MODE, Localize(L"stream_unrecognized"), MC_REMOTE_TRANSCODE_UNRECOGNIZED);
            AddChoice(dialog, IDC_STREAMING_MODE, Localize(L"stream_transcode"), MC_REMOTE_TRANSCODE_ALWAYS);

            AddChoice(dialog, IDC_STREAMING_ENCODER, L"MP3", MC_REMOTE_TRANSCODER_MP3);
            AddChoice(dialog, IDC_STREAMING_ENCODER, L"Opus", MC_REMOTE_TRANSCODER_OPUS);
            AddChoice(dialog, IDC_STREAMING_ENCODER, L"Ogg Vorbis", MC_REMOTE_TRANSCODER_OGG);
            AddChoice(dialog, IDC_STREAMING_ENCODER, Localize(L"flac_lossless"), MC_REMOTE_TRANSCODER_FLAC);
            AddChoice(dialog, IDC_STREAMING_ENCODER, L"AAC", MC_REMOTE_TRANSCODER_AAC);

            for (const auto rate : StreamingBitratesKbps) {
                AddChoice(dialog, IDC_STREAMING_BITRATE, std::to_wstring(rate) + L" kbps", rate);
            }

            DialogLayout::Connections(dialog);
            wtl::CenterDialog(dialog);
            ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
            LVCOLUMNW column {};
            column.mask = LVCF_WIDTH;
            ListView_InsertColumn(list, 0, &column);
            serverList.Attach(list);
            serverList.FillColumn(0);

            if (this->settings.remotes.empty()) {
                Add();
            }
            else {
                const auto* initial = FindServer(this->settings.remotes, selected);
                Populate(initial ? static_cast<int>(initial - this->settings.remotes.data()) : 0);
            }
        }

        void Populate(int index) {
            loading = true;
            ListView_DeleteAllItems(list);

            for (int i = 0; i < static_cast<int>(this->settings.remotes.size()); ++i) {
                auto title = wtl::Wide(this->settings.remotes[i].Title());
                LVITEMW item {};
                item.mask = LVIF_TEXT;
                item.iItem = i;
                item.pszText = title.data();
                ListView_InsertItem(list, &item);
                ListView_SetCheckState(list, i, this->settings.IsOpen(this->settings.remotes[i].id));
            }

            if (index >= 0) {
                constexpr UINT state = LVIS_SELECTED | LVIS_FOCUSED;
                ListView_SetItemState(list, index, state, state);
                ListView_EnsureVisible(list, index, FALSE);
            }

            LoadRow(index);
        }

        void RowChanged(const NMLISTVIEW& change) {
            const int row = change.iItem;
            if (row < 0 || row >= static_cast<int>(this->settings.remotes.size()) || !(change.uChanged & LVIF_STATE)) {
                return;
            }

            const UINT changed = change.uOldState ^ change.uNewState;
            if (changed & LVIS_STATEIMAGEMASK) {
                this->settings.SetOpen(this->settings.remotes[row].id, ListView_GetCheckState(this->list, row) != FALSE);
                ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            }

            if ((changed & LVIS_SELECTED) && (change.uNewState & LVIS_SELECTED)) {
                LoadRow(row);
            }
        }

        void LoadRow(int row) {
            // Filling controls sends synchronous EN_CHANGE notifications. They
            // must never copy a previous row's credentials into the new row.
            loading = true;
            current = row;
            const Server empty;
            const Server& s = row < 0 ? empty : this->settings.remotes[row];
            SetDlgItemTextW(dialog, IDC_SERVER_NAME, wtl::Wide(s.name).c_str());
            SetDlgItemTextW(dialog, IDC_SERVER_HOST, wtl::Wide(s.host).c_str());
            SetDlgItemTextW(dialog, IDC_SERVER_PASSWORD, wtl::Wide(s.password).c_str());

            if (row >= 0) {
                SetDlgItemInt(dialog, IDC_METADATA_PORT, s.websocketPort, FALSE);
                SetDlgItemInt(dialog, IDC_AUDIO_PORT, s.httpPort, FALSE);
            }
            else {
                SetDlgItemTextW(dialog, IDC_METADATA_PORT, L"");
                SetDlgItemTextW(dialog, IDC_AUDIO_PORT, L"");
            }

            SelectChoice(dialog, IDC_STREAMING_MODE, s.transcodeMode);
            SelectChoice(dialog, IDC_STREAMING_ENCODER, s.encoder);
            if (!SelectChoice(dialog, IDC_STREAMING_BITRATE, s.bitrate)) {
                AddChoice(dialog, IDC_STREAMING_BITRATE, std::to_wstring(s.bitrate) + L" kbps", s.bitrate);
                SelectChoice(dialog, IDC_STREAMING_BITRATE, s.bitrate);
            }
            CheckDlgButton(dialog, IDC_SERVER_TLS, s.tls);
            CheckDlgButton(dialog, IDC_ALLOW_UNTRUSTED, s.allowUntrusted);
            CheckDlgButton(dialog, IDC_SERVER_PLAYBACK, s.controlPlayback);
            EnableFields();
            loading = false;
            Validate();
        }

        void EnableFields() {
            const bool available = current >= 0;
            for (int id : { IDC_SERVER_NAME, IDC_SERVER_PLAYBACK, IDC_SERVER_REMOVE }) {
                EnableWindow(GetDlgItem(dialog, id), available);
            }

            /* a local server uses the plugin's live endpoint and credentials. */
            const bool endpoint = available && !this->settings.remotes[this->current].connectLocal;
            for (int id : { IDC_SERVER_HOST, IDC_SERVER_PASSWORD, IDC_METADATA_PORT, IDC_AUDIO_PORT, IDC_SERVER_TLS }) {
                EnableWindow(GetDlgItem(this->dialog, id), endpoint);
            }
            EnableWindow(GetDlgItem(dialog, IDC_ALLOW_UNTRUSTED), endpoint && this->settings.remotes[current].tls);

            // Server playback bypasses local streaming. Disable the choices
            // without clearing the user's preferred encoder or lossy bitrate.
            const bool streaming = available && !this->settings.remotes[current].controlPlayback;
            const bool encoding = streaming && this->settings.remotes[current].transcodeMode != MC_REMOTE_TRANSCODE_ORIGINAL;
            const bool lossless = available && this->settings.remotes[current].encoder == MC_REMOTE_TRANSCODER_FLAC;
            EnableWindow(GetDlgItem(dialog, IDC_STREAMING_MODE), streaming);
            EnableWindow(GetDlgItem(dialog, IDC_STREAMING_ENCODER), encoding);
            EnableWindow(GetDlgItem(dialog, IDC_STREAMING_BITRATE), encoding && !lossless);
            ShowWindow(GetDlgItem(dialog, IDC_STREAMING_BITRATE), lossless ? SW_HIDE : SW_SHOWNA);
        }

        bool Validate() {
            auto problem = ValidateServers(this->settings.remotes);
            for (const auto& server : this->settings.remotes) {
                if (this->settings.TitleInUse(server.Title(), server.id)) {
                    problem = L"Library names must be unique.";
                    break;
                }
            }
            DialogLayout::Message(dialog, problem, IDC_SERVER_MESSAGE);
            EnableWindow(GetDlgItem(dialog, IDOK), problem.empty());
            return problem.empty();
        }

        void ReadFields() {
            auto& s = this->settings.remotes[current];
            const Server previous = s;
            s.name = wtl::Utf8(Trim(wtl::DialogText(dialog, IDC_SERVER_NAME)));
            s.host = wtl::Utf8(Trim(wtl::DialogText(dialog, IDC_SERVER_HOST)));
            s.password = wtl::Utf8(wtl::DialogText(dialog, IDC_SERVER_PASSWORD));
            s.websocketPort = wtl::DialogUnsigned(dialog, IDC_METADATA_PORT).value_or(0);
            s.httpPort = wtl::DialogUnsigned(dialog, IDC_AUDIO_PORT).value_or(0);
            ReadChoice(dialog, IDC_STREAMING_MODE, s.transcodeMode);
            ReadChoice(dialog, IDC_STREAMING_ENCODER, s.encoder);
            ReadChoice(dialog, IDC_STREAMING_BITRATE, s.bitrate);
            s.tls = IsDlgButtonChecked(dialog, IDC_SERVER_TLS) == BST_CHECKED;
            s.allowUntrusted = s.tls && IsDlgButtonChecked(dialog, IDC_ALLOW_UNTRUSTED) == BST_CHECKED;
            s.controlPlayback = IsDlgButtonChecked(dialog, IDC_SERVER_PLAYBACK) == BST_CHECKED;

            if (!s.SameEndpoint(previous)) {
                // Never carry a saved password or trust exception to a new
                // endpoint. A new profile can still be filled in top to bottom.
                loading = true;
                if (const auto* saved = FindServer(original, s.id)) {
                    s.password = s.SameEndpoint(*saved) ? saved->password : "";
                    SetDlgItemTextW(dialog, IDC_SERVER_PASSWORD, wtl::Wide(s.password).c_str());
                }

                s.allowUntrusted = false;
                CheckDlgButton(dialog, IDC_ALLOW_UNTRUSTED, FALSE);
                loading = false;
            }

            auto title = wtl::Wide(s.Title());
            ListView_SetItemText(list, current, 0, title.data());
            EnableFields();
            Validate();
        }

        void Add() {
            Server profile;
            profile.id = this->settings.NextId();
            this->settings.SetOpen(profile.id, true);
            profile.host = "localhost";
            this->settings.remotes.push_back(std::move(profile));
            Populate(static_cast<int>(this->settings.remotes.size()) - 1);
            SetFocus(GetDlgItem(dialog, IDC_SERVER_NAME));
        }

        void Remove() {
            const auto prompt = Localize(L"remove_connection") + L"\n\n" + wtl::Wide(this->settings.remotes[current].Title());
            if (MessageBoxW(dialog, prompt.c_str(), Localize(L"connections").c_str(),
                    MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES)
            {
                return;
            }

            this->settings.SetOpen(this->settings.remotes[this->current].id, false);
            this->settings.remotes.erase(this->settings.remotes.begin() + this->current);
            Populate(std::min(current, static_cast<int>(this->settings.remotes.size()) - 1));
        }

        INT_PTR Command(int id, int event) {
            if (id == IDCANCEL || (id == IDOK && Validate())) {
                EndDialog(dialog, id);
            }
            else if (id == IDC_SERVER_NEW) {
                Add();
            }
            else if (current >= 0 && id == IDC_SERVER_REMOVE) {
                Remove();
            }
            else if (current >= 0 && (event == EN_CHANGE || event == BN_CLICKED || event == CBN_SELCHANGE)) {
                ReadFields();
            }
            else {
                return FALSE;
            }

            return TRUE;
        }

        const Servers& original;
        LibraryId selected;
        HWND dialog = nullptr;
        HWND list = nullptr;
        wtl::ListView serverList;
        int current = -1;
        bool loading = true;
    };
}

std::optional<LibrarySettings> EditConnections(HWND parent, const LibrarySettings& settings, LibraryId selected) {
    Editor editor(settings, selected);
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SERVER), parent,
        Editor::DialogProc, reinterpret_cast<LPARAM>(&editor));
    if (result == IDOK) {
        return std::move(editor.settings);
    }

    return {};
}
