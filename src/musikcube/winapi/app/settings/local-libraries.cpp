#include "app/dialogs/dialog-layout.h"
#include "app/dialogs/dialogs.h"
#include "app/library/connections.h"
#include "library-list.h"
#include "localization.h"
#include "resources/resources.h"
#include "shared/controls/dialog-input.h"
#include "shared/layout/measure.h"
#include "shared/layout/window-placement.h"
#include "shared/text/encoding.h"
#include "shared/theme/caption-theme.h"
#include <atlbase.h>
#include <shlobj.h>

namespace api = musik::core::api;

namespace {
    using Paths = std::vector<std::string>;

    Paths chooseFolders(HWND parent, bool multiple) {
        const auto check = [](HRESULT result) {
            if (FAILED(result)) {
                throw api::Error(MC_ERROR_IO);
            }
        };
        CComPtr<IFileOpenDialog> picker;
        check(picker.CoCreateInstance(CLSID_FileOpenDialog));
        DWORD options;
        check(picker->GetOptions(&options));
        if (multiple) {
            options |= FOS_ALLOWMULTISELECT;
        }
        else {
            check(picker->SetTitle(Localize(L"choose_library").c_str()));
        }
        check(picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM));
        const auto result = picker->Show(parent);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            return {};
        }
        check(result);

        CComPtr<IShellItemArray> items;
        check(picker->GetResults(&items));
        DWORD count;
        check(items->GetCount(&count));
        Paths paths;
        for (DWORD i = 0; i < count; ++i) {
            CComPtr<IShellItem> item;
            CComHeapPtr<wchar_t> path;
            check(items->GetItemAt(i, &item));
            check(item->GetDisplayName(SIGDN_FILESYSPATH, &path));
            paths.push_back(wtl::Utf8(path.m_pData));
        }
        return paths;
    }

    class LocalLibraries {
    public:
        explicit LocalLibraries(Connections& connections)
        : connections(connections)
        , draft(connections.Settings()) {}

        void Show(HWND parent, std::optional<LibraryId> selected) {
            this->selected = selected;
            DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_LOCAL_LIBRARIES), parent, DialogProc,
                reinterpret_cast<LPARAM>(this));
        }

    private:
        struct Folders {
            Paths paths;
            bool changed = false;
        };

        static INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
            if (message == WM_INITDIALOG) {
                SetWindowLongPtrW(dialog, DWLP_USER, l);
            }
            auto* editor = reinterpret_cast<LocalLibraries*>(GetWindowLongPtrW(dialog, DWLP_USER));
            if (!editor) {
                return FALSE;
            }
            try {
                if (message == WM_INITDIALOG) {
                    editor->Initialize(dialog);
                    return editor->selected.has_value();
                }
                if (message == WM_NOTIFY) {
                    return editor->libraries.Notify(l);
                }
                if (message == WM_COMMAND && !editor->loading) {
                    return editor->Command(LOWORD(w), HIWORD(w));
                }
            }
            catch (const api::Error& error) {
                editor->Message(wtl::Wide(error.what()));
                return TRUE;
            }
            return FALSE;
        }

        static LRESULT CALLBACK NameProc(HWND edit, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            if (w == VK_RETURN) {
                if (message == WM_GETDLGCODE) {
                    return DLGC_WANTMESSAGE;
                }
                if (message == WM_KEYDOWN) {
                    /* EN_CHANGE already updated the draft. leave Apply to the dialog. */
                    const auto dialog = GetParent(edit);
                    if (IsWindowEnabled(GetDlgItem(dialog, IDOK))) {
                        const auto list = GetDlgItem(dialog, IDC_LIBRARY_LIST);
                        SendMessageW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(list), TRUE);
                    }
                    return 0;
                }
                if (message == WM_CHAR) {
                    return 0;
                }
            }
            return DefSubclassProc(edit, message, w, l);
        }

        void Initialize(HWND dialog) {
            this->dialog = dialog;
            SetWindowSubclass(GetDlgItem(dialog, IDC_NAME), NameProc, 0, 0);
            LocalizeDialog(dialog);
            wtl::ApplyCaptionTheme(dialog);
            DialogLayout::LocalLibraries(dialog);
            wtl::CenterDialog(dialog);
            this->libraries.Attach(dialog, [this](int row) {
                this->LoadRow(row);
            });
            if (this->selected) {
                this->libraries.Populate(this->libraries.RowFor(*this->selected));
            }
            else {
                this->Add(this->draft.NewLocal(""));
            }
        }

        LibraryId Id() const { return this->libraries.Id(this->row); }

        mc_local_library_options& Options() {
            return this->row ? this->draft.locals[this->row - 1].options : this->draft.defaultLocal;
        }

        bool PendingOpen(const musik::cube::SavedLocalLibrary& local) const {
            return !local.IsNew() && !this->connections.Settings().IsLocal(local.id);
        }

        void Message(const std::wstring& text) { DialogLayout::Message(this->dialog, text, IDC_MESSAGE); }

        bool Validate() {
            const auto problem = this->libraries.ValidateNames();
            EnableWindow(GetDlgItem(this->dialog, IDOK), problem.empty());
            EnableWindow(GetDlgItem(this->dialog, IDC_LIBRARY_REMOVE),
                this->row && !this->draft.locals[this->row - 1].name.empty());
            const bool pending = this->row && this->PendingOpen(this->draft.locals[this->row - 1]);
            this->Message(problem.empty() && pending ? Localize(L"library_pending_open") : problem);
            return problem.empty();
        }

        void LoadRow(int row) {
            this->loading = true;
            this->row = row;
            this->originalName = this->libraries.Title(row);
            SetDlgItemTextW(this->dialog, IDC_NAME, this->originalName.c_str());
            EnableWindow(GetDlgItem(this->dialog, IDC_NAME), row != 0);
            CheckDlgButton(this->dialog, IDC_SCAN_STARTUP, this->Options().scan_on_startup);
            CheckDlgButton(this->dialog, IDC_REMOVE_MISSING, this->Options().remove_missing_files);
            this->loading = false;
            this->Validate();

            const auto id = this->Id();
            if (!this->folders.count(id) && this->connections.Settings().IsLocal(id)) {
                try {
                    this->folders.emplace(id, Folders { this->connections.LocalFolders(id) });
                }
                catch (const api::Error& error) {
                    this->Message(Localize(L"folders_unavailable") + L" " + wtl::Wide(error.what()));
                }
            }
            this->ShowFolders();
        }

        void ShowFolders(int selection = -1) {
            const auto list = GetDlgItem(this->dialog, IDC_FOLDER_LIST);
            const auto found = this->folders.find(this->Id());
            const bool available = found != this->folders.end();
            EnableWindow(GetDlgItem(this->dialog, IDC_ADD_FOLDER), available);
            EnableWindow(list, available);
            wtl::ScopedRedrawPause pause(list);
            SendMessageW(list, LB_RESETCONTENT, 0, 0);
            int width = 0;
            if (available) {
                const wtl::TextMetrics metrics(list);
                for (const auto& path : found->second.paths) {
                    const auto text = wtl::Wide(path);
                    SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
                    width = std::max(width, metrics.Width(text) + metrics.Width(L"  "));
                }
            }
            SendMessageW(list, LB_SETHORIZONTALEXTENT, width, 0);
            SendMessageW(list, LB_SETCURSEL, selection, 0);
            this->UpdateRemoveFolder();
        }

        int SelectedFolder() const {
            return static_cast<int>(SendDlgItemMessageW(this->dialog, IDC_FOLDER_LIST, LB_GETCURSEL, 0, 0));
        }

        void UpdateRemoveFolder() {
            EnableWindow(GetDlgItem(this->dialog, IDC_REMOVE_FOLDER), this->SelectedFolder() >= 0);
        }

        void AddFolders() {
            auto& roots = this->folders.at(this->Id());
            int selected = -1;
            for (auto& path : chooseFolders(this->dialog, true)) {
                /* the indexer returns directory names with a trailing separator. */
                if (!path.empty() && path.back() != '\\') {
                    path += '\\';
                }
                const auto match = std::find_if(roots.paths.begin(), roots.paths.end(), [&](const auto& other) {
                    return CompareStringOrdinal(wtl::Wide(path).c_str(), -1, wtl::Wide(other).c_str(), -1, TRUE) ==
                        CSTR_EQUAL;
                });
                selected = static_cast<int>(match - roots.paths.begin());
                if (match == roots.paths.end()) {
                    roots.paths.push_back(std::move(path));
                    roots.changed = true;
                }
            }
            if (selected >= 0) {
                this->ShowFolders(selected);
            }
        }

        void RemoveFolder() {
            const auto index = this->SelectedFolder();
            if (index >= 0) {
                auto& roots = this->folders.at(this->Id());
                roots.paths.erase(roots.paths.begin() + index);
                roots.changed = true;
                this->ShowFolders(std::min(index, static_cast<int>(roots.paths.size()) - 1));
            }
        }

        void Add(musik::cube::SavedLocalLibrary local) {
            if (local.IsNew()) {
                this->folders.try_emplace(local.id);
            }
            this->draft.SetOpen(local.id, true);
            this->draft.locals.push_back(std::move(local));
            this->libraries.Populate(static_cast<int>(this->draft.locals.size()));
            SetFocus(GetDlgItem(this->dialog, IDC_NAME));
            SendDlgItemMessageW(this->dialog, IDC_NAME, EM_SETSEL, 0, -1);
        }

        void Open() {
            const auto paths = chooseFolders(this->dialog, false);
            if (paths.empty()) {
                return;
            }
            const auto& path = paths.front();
            try {
                this->Add(this->draft.ExistingLocal(std::filesystem::u8path(path).filename().u8string(), path));
            }
            catch (const api::Error& error) {
                this->Message(
                    Localize(error.Result() == MC_ERROR_INVALID_ARGUMENT ? L"library_duplicate" : L"choose_library"));
            }
        }

        void Remove() {
            const auto prompt =
                Localize(L"remove_library") + L"\n\n" + wtl::Wide(this->draft.locals[this->row - 1].name);
            if (MessageBoxW(this->dialog, prompt.c_str(), Localize(L"local_libraries").c_str(),
                    MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES)
            {
                return;
            }
            this->DiscardRow();
        }

        void DiscardRow() {
            this->folders.erase(this->Id());
            this->draft.SetOpen(this->Id(), false);
            this->draft.locals.erase(this->draft.locals.begin() + this->row - 1);
            this->libraries.Populate(this->row - 1);
        }

        void FinishName() {
            const auto& local = this->draft.locals[this->row - 1];
            if (!local.name.empty()) {
                this->originalName = wtl::Wide(local.name);
            }
            else if (local.IsNew() && this->originalName.empty()) {
                this->DiscardRow();
            }
            else {
                SetDlgItemTextW(this->dialog, IDC_NAME, this->originalName.c_str());
            }
        }

        void Rename() {
            auto text = wtl::DialogText(this->dialog, IDC_NAME);
            constexpr auto space = L" \t\r\n";
            text.erase(0, text.find_first_not_of(space));
            text.erase(text.find_last_not_of(space) + 1);
            this->draft.locals[this->row - 1].name = wtl::Utf8(text);
            this->libraries.UpdateTitle(this->row);
            this->Validate();
        }

        void Apply() {
            if (!this->Validate()) {
                return;
            }
            std::wstring databases;
            for (const auto& local : this->draft.locals) {
                if (this->PendingOpen(local)) {
                    databases += L"\n" + (std::filesystem::u8path(local.directory) / L"musik.db").wstring();
                }
            }
            if (!databases.empty()) {
                const auto prompt = Localize(L"confirm_open_library") + L"\n" + databases;
                if (MessageBoxW(this->dialog, prompt.c_str(), Localize(L"local_libraries").c_str(),
                        MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
                {
                    return;
                }
            }

            try {
                this->connections.ApplyLocalLibraries(this->draft);
            }
            catch (const api::Error& error) {
                this->Message(error.Result() == MC_ERROR_STALE_SNAPSHOT
                        ? Localize(L"libraries_stale")
                        : Localize(L"libraries_save_failed") + L" " + wtl::Wide(error.what()));
                return;
            }

            /* each library saves its own paths. retry only outstanding changes. */
            for (auto& [id, roots] : this->folders) {
                if (!roots.changed) {
                    continue;
                }
                const auto result = this->connections.SetLocalFolders(id, roots.paths);
                if (result != MC_OK) {
                    const auto row = this->libraries.RowFor(id);
                    const bool stale = result == MC_ERROR_STALE_SNAPSHOT;
                    if (stale) {
                        this->folders.erase(id);
                    }
                    this->libraries.Populate(row);
                    this->Message(stale
                            ? Localize(L"folders_stale")
                            : Localize(L"folders_save_failed") + L" " + wtl::Wide(api::Error(result).what()));
                    return;
                }
                roots.changed = false;
            }
            EndDialog(this->dialog, IDOK);
        }

        INT_PTR Command(int id, int event) {
            switch (id) {
                case IDCANCEL:
                    EndDialog(this->dialog, IDCANCEL);
                    break;
                case IDOK:
                    this->Apply();
                    break;
                case IDC_LIBRARY_NEW:
                    this->Add(this->draft.NewLocal(""));
                    break;
                case IDC_LIBRARY_OPEN:
                    this->Open();
                    break;
                case IDC_LIBRARY_REMOVE:
                    if (this->row) {
                        this->Remove();
                    }
                    break;
                case IDC_NAME:
                    if (event == EN_CHANGE && this->row) {
                        this->Rename();
                    }
                    else if (event == EN_KILLFOCUS && this->row) {
                        this->FinishName();
                    }
                    break;
                case IDC_SCAN_STARTUP:
                    this->Options().scan_on_startup = IsDlgButtonChecked(this->dialog, id) == BST_CHECKED;
                    break;
                case IDC_REMOVE_MISSING:
                    this->Options().remove_missing_files = IsDlgButtonChecked(this->dialog, id) == BST_CHECKED;
                    break;
                case IDC_FOLDER_LIST:
                    if (event == LBN_SELCHANGE) {
                        this->UpdateRemoveFolder();
                    }
                    break;
                case IDC_ADD_FOLDER:
                    this->AddFolders();
                    break;
                case IDC_REMOVE_FOLDER:
                    this->RemoveFolder();
                    break;
                default:
                    return FALSE;
            }
            return TRUE;
        }

        Connections& connections;
        LibrarySettings draft;
        LibraryList libraries { this->draft, LibraryList::Kind::Local };
        std::map<LibraryId, Folders> folders;
        HWND dialog = nullptr;
        std::optional<LibraryId> selected;
        std::wstring originalName;
        int row = 0;
        bool loading = true;
    };
}

void EditLocalLibraries(HWND parent, Connections& connections, std::optional<LibraryId> selected) {
    LocalLibraries(connections).Show(parent, selected);
}
