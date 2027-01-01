#pragma once

#include "server.h"
#include "shared/controls/list-view.h"

/* the checkboxes control tab visibility independently of the row being edited. */
class LibraryList {
public:
    enum class Kind { Local, Remote };

    LibraryList(LibrarySettings& draft, Kind kind);

    void Attach(HWND dialog, std::function<void(int)> selected);
    INT_PTR Notify(LPARAM notification);
    void Populate(int row);
    int RowFor(LibraryId id) const;
    LibraryId Id(int row) const;
    std::wstring Title(int row) const;
    void UpdateTitle(int row);
    std::wstring ValidateNames() const;

private:
    int Count() const;
    void SyncChecks();

    LibrarySettings& draft;
    Kind kind;
    HWND list = nullptr;
    wtl::ListView view;
    std::function<void(int)> selected;
    bool loading = true;
};
