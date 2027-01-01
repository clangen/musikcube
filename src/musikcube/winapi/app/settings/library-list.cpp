#include "library-list.h"
#include "localization.h"
#include "resources/resources.h"
#include "shared/text/encoding.h"

LibraryList::LibraryList(LibrarySettings& draft, Kind kind)
: draft(draft)
, kind(kind) {
}

void LibraryList::Attach(HWND dialog, std::function<void(int)> selected) {
    this->selected = std::move(selected);
    this->list = GetDlgItem(dialog, IDC_LIBRARY_LIST);
    ListView_SetExtendedListViewStyle(this->list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    LVCOLUMNW column {};
    column.mask = LVCF_WIDTH;
    ListView_InsertColumn(this->list, 0, &column);
    this->view.Attach(this->list);
    this->view.FillColumn(0);
}

int LibraryList::Count() const {
    return this->kind == Kind::Local ? static_cast<int>(this->draft.locals.size()) + 1
                                     : static_cast<int>(this->draft.remotes.size());
}

LibraryId LibraryList::Id(int row) const {
    if (this->kind == Kind::Remote) {
        return this->draft.remotes[row].id;
    }
    return row ? this->draft.locals[row - 1].id : DefaultLocalLibrary;
}

int LibraryList::RowFor(LibraryId id) const {
    for (int row = 0; row < this->Count(); ++row) {
        if (this->Id(row) == id) {
            return row;
        }
    }
    return 0;
}

std::wstring LibraryList::Title(int row) const {
    if (this->kind == Kind::Remote) {
        return wtl::Wide(this->draft.remotes[row].Title());
    }
    return row ? wtl::Wide(this->draft.locals[row - 1].name) : Localize(L"local");
}

void LibraryList::UpdateTitle(int row) {
    auto title = this->Title(row);
    ListView_SetItemText(this->list, row, 0, title.data());
}

std::wstring LibraryList::ValidateNames() const {
    const auto local = Localize(L"local");
    for (int row = this->kind == Kind::Local ? 1 : 0; row < this->Count(); ++row) {
        const auto title = this->Title(row);
        if (title.empty()) {
            return Localize(L"library_name_required");
        }
        if (this->draft.TitleInUse(wtl::Utf8(title), this->Id(row)) ||
            CompareStringOrdinal(title.c_str(), -1, local.c_str(), -1, TRUE) == CSTR_EQUAL)
        {
            return Localize(L"library_name_unique");
        }
    }
    return {};
}

void LibraryList::SyncChecks() {
    /* hiding the last tab restores the default local tab. */
    this->loading = true;
    for (int row = 0; row < this->Count(); ++row) {
        ListView_SetCheckState(this->list, row, this->draft.IsOpen(this->Id(row)));
    }
    this->loading = false;
}

void LibraryList::Populate(int row) {
    this->loading = true;
    ListView_DeleteAllItems(this->list);
    for (int i = 0; i < this->Count(); ++i) {
        auto title = this->Title(i);
        LVITEMW item {};
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = title.data();
        ListView_InsertItem(this->list, &item);
    }
    if (row >= 0) {
        constexpr UINT state = LVIS_SELECTED | LVIS_FOCUSED;
        ListView_SetItemState(this->list, row, state, state);
        ListView_EnsureVisible(this->list, row, FALSE);
    }
    this->SyncChecks();
    this->selected(row);
}

INT_PTR LibraryList::Notify(LPARAM notification) {
    const auto& header = *reinterpret_cast<NMHDR*>(notification);
    if (header.hwndFrom != this->list) {
        return FALSE;
    }
    if (header.code == NM_CUSTOMDRAW) {
        const auto result = wtl::ListView::DrawCheckList(*reinterpret_cast<NMCUSTOMDRAW*>(notification));
        SetWindowLongPtrW(GetParent(this->list), DWLP_MSGRESULT, result);
        return TRUE;
    }
    if (this->loading || header.code != LVN_ITEMCHANGED) {
        return FALSE;
    }

    const auto& change = *reinterpret_cast<NMLISTVIEW*>(notification);
    const int row = change.iItem;
    if (row < 0 || row >= this->Count() || !(change.uChanged & LVIF_STATE)) {
        return FALSE;
    }

    const UINT changed = change.uOldState ^ change.uNewState;
    if (changed & LVIS_STATEIMAGEMASK) {
        this->draft.SetOpen(this->Id(row), ListView_GetCheckState(this->list, row) != FALSE);
        this->SyncChecks();
        constexpr UINT state = LVIS_SELECTED | LVIS_FOCUSED;
        ListView_SetItemState(this->list, row, state, state);
    }
    if ((changed & LVIS_SELECTED) && (change.uNewState & LVIS_SELECTED)) {
        this->selected(row);
    }
    return FALSE;
}
