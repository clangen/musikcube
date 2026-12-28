#include "resources/resources.h"
#include "dialog-layout.h"
#include "shared/theme/caption-theme.h"
#include "shared/layout/window-placement.h"
#include "app/settings/localization.h"
#include <windows.h>
#include <shlobj.h>
#include <atlbase.h>
#include <musikcore/indexer.hpp>
#include "shared/text/encoding.h"

namespace api = musik::core::api;
namespace {
    struct Folders {
        api::Indexer& indexer;
        std::vector<std::string> paths;
    };

    void Reload(HWND h, Folders& f) {
        f.paths = f.indexer.Paths();
        SendDlgItemMessage(h, IDC_FOLDER_LIST, LB_RESETCONTENT, 0, 0);

        for (auto& path : f.paths) {
            SendDlgItemMessageW(h, IDC_FOLDER_LIST, LB_ADDSTRING, 0, (LPARAM) wtl::Wide(path).c_str());
        }
    }

    INT_PTR CALLBACK Proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* f = reinterpret_cast<Folders*>(GetWindowLongPtr(h, DWLP_USER));

        try {
            if (msg == WM_INITDIALOG) {
                LocalizeDialog(h);
                DialogLayout::Folders(h);
                wtl::ApplyCaptionTheme(h);
                wtl::CenterDialog(h);
                SetWindowLongPtr(h, DWLP_USER, l);
                Reload(h, *reinterpret_cast<Folders*>(l));
            }
            else if (msg == WM_COMMAND && f) {
                mc_result result = MC_OK;

                switch (LOWORD(w)) {
                    case IDC_ADD_FOLDER: {
                        CComPtr<IFileOpenDialog> picker;

                        if (FAILED(picker.CoCreateInstance(CLSID_FileOpenDialog))) {
                            throw std::runtime_error("Could not open folder picker.");
                        }

                        DWORD options;
                        picker->GetOptions(&options);
                        picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);

                        if (SUCCEEDED(picker->Show(h))) {
                            CComPtr<IShellItem> item;
                            CComHeapPtr<wchar_t> path;

                            if (SUCCEEDED(picker->GetResult(&item)) &&
                                SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                            {
                                result = f->indexer.AddPath(wtl::Utf8(path.m_pData));

                                if (result == MC_OK) {
                                    result = f->indexer.Schedule(MC_INDEXER_SCAN_LOCAL);
                                }

                                Reload(h, *f);
                            }
                        }
                        break;
                    }

                    case IDC_REMOVE_FOLDER: {
                        int i = (int) SendDlgItemMessage(h, IDC_FOLDER_LIST, LB_GETCURSEL, 0, 0);

                        if (i >= 0) {
                            result = f->indexer.RemovePath(f->paths.at(i));
                            Reload(h, *f);
                        }
                        break;
                    }

                    case IDC_SCAN_FOLDERS:
                        result = f->indexer.Schedule(MC_INDEXER_SCAN_LOCAL);
                        break;
                    case IDC_STOP_SCAN:
                        result = f->indexer.Cancel();
                        break;
                    case IDOK:
                    case IDCANCEL:
                        EndDialog(h, LOWORD(w));
                        break;
                }

                if (result != MC_OK) {
                    throw api::Error(result);
                }
            }
            else {
                return FALSE;
            }
        }
        catch (const std::exception& e) {
            MessageBoxA(h, e.what(), "Music folders", MB_ICONERROR);
        }

        return TRUE;
    }
}

void ManageFolders(HWND parent, api::Indexer& indexer) {
    Folders f { indexer };
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_FOLDERS), parent, Proc, (LPARAM) &f);
}
