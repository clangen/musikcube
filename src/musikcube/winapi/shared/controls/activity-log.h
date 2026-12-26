#pragma once
#include <atlbase.h>
#include <atlapp.h>
#include <atlwin.h>
#include <atlctrls.h>
#include <atlgdi.h>
#include "list-view.h"
#include "list-view-model.h"
#include <deque>
#include <string>

namespace wtl {
    class ActivityLog : public CWindowImpl<ActivityLog>, private ListViewModel {
    public:
        struct Actions {
            std::wstring copy, selectAll;
        };

        DECLARE_WND_CLASS(L"WtlActivityLog")
        BEGIN_MSG_MAP(ActivityLog)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_DPICHANGED, OnDpi)
        MESSAGE_HANDLER(WM_CLOSE, OnClose)
        MESSAGE_HANDLER(WM_SETFOCUS, OnFocus)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
        NOTIFY_HANDLER(ListId, LVN_GETDISPINFO, OnDisplayInfo)
        NOTIFY_HANDLER(ListId, LVN_KEYDOWN, OnKeyDown)
        END_MSG_MAP()

        void Append(const std::wstring& message);
        void Open(HWND owner, const wchar_t* title, Actions actions);
        void ApplyTheme();

    private:
        struct Entry {
            std::wstring time, message;
            size_t Size() const { return this->time.size() + this->message.size() + 3; }
        };

        static constexpr int ListId = 1;

        int Count() const override;
        std::wstring Text(int row, int column) const override;
        LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnClose(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnFocus(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnContextMenu(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnDisplayInfo(int, LPNMHDR, BOOL&);
        LRESULT OnKeyDown(int, LPNMHDR, BOOL&);
        LRESULT OnDpi(UINT, WPARAM, LPARAM, BOOL&);
        void UpdateFont();
        void CopySelection();

        CFont font;
        CListViewCtrl view;
        ListView list;
        Actions actions;
        std::deque<Entry> entries;
        size_t characters = 0;
    };
}
