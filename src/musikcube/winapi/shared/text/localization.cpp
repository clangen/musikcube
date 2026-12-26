#include "localization.h"

namespace wtl {
    namespace {
        struct Translation {
            HWND dialog;
            Translate translate;
        };

        void TranslateWindowText(HWND window, Translate translate) {
            int length = GetWindowTextLengthW(window);

            if (length <= 0) {
                return;
            }

            std::wstring original(static_cast<size_t>(length) + 1, L'\0');
            original.resize(GetWindowTextW(window, original.data(), length + 1));
            auto translated = translate(original);

            if (translated != original) {
                SetWindowTextW(window, translated.c_str());
            }
        }

        BOOL CALLBACK TranslateDialogControl(HWND control, LPARAM data) {
            const auto& translation = *reinterpret_cast<const Translation*>(data);

            if (GetParent(control) != translation.dialog) {
                return TRUE;
            }

            wchar_t name[32] {};
            GetClassNameW(control, name, static_cast<int>(std::size(name)));

            if (wcscmp(name, L"Static") == 0 || wcscmp(name, L"Button") == 0) {
                TranslateWindowText(control, translation.translate);
            }

            return TRUE;
        }
    }

    void TranslateDialog(HWND dialog, Translate translate) {
        TranslateWindowText(dialog, translate);
        Translation translation { dialog, translate };
        EnumChildWindows(dialog, TranslateDialogControl, reinterpret_cast<LPARAM>(&translation));
    }
}
