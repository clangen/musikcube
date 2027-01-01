#include "app/dialogs/dialog-layout.h"
#include "dialogs.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include "shared/ServerSettings.h"
#include "shared/controls/dialog-input.h"
#include "shared/layout/window-placement.h"
#include "shared/text/encoding.h"
#include "shared/theme/caption-theme.h"
#include <musikcore/plugins.hpp>
#include <algorithm>

namespace api = musik::core::api;

namespace serverprefs = musik::serverprefs;

namespace {
    /* this dialog edits the local server plugin even when browsing a remote library. */
    struct Binding {
        int control;
        const char* key;
    };

    constexpr Binding Metadata { IDC_ALLOW_INCOMING, serverprefs::MetadataEnabled };
    constexpr Binding Audio { IDC_ALLOW_INCOMING, serverprefs::AudioEnabled };

    constexpr Binding Options[] {
        { IDC_USE_IPV6, serverprefs::UseIpv6 },
        { IDC_WAIT_FOR_TRANSCODING, serverprefs::SynchronousTranscoding },
    };

    constexpr Binding Numbers[] {
        { IDC_METADATA_PORT, serverprefs::MetadataPort },
        { IDC_AUDIO_PORT, serverprefs::AudioPort },
        { IDC_CACHE_COUNT, serverprefs::CacheCount },
        { IDC_TRANSCODE_LIMIT, serverprefs::ActiveTranscodeLimit },
    };

    constexpr Binding Password { IDC_SERVER_PASSWORD, serverprefs::Password };

    void ShowError(HWND dialog, const wchar_t* key, int control = 0) {
        MessageBoxW(dialog, Localize(key).c_str(), Localize(L"server_settings").c_str(), MB_ICONWARNING);

        if (control) {
            SetFocus(GetDlgItem(dialog, control));
            SendDlgItemMessageW(dialog, control, EM_SETSEL, 0, -1);
        }
    }

    struct Editor {
        api::Context& context;
        std::vector<api::SettingField> fields;
        bool pendingApply = false;

        const api::SettingField& Field(const Binding& binding) const {
            auto field = std::find_if(fields.begin(), fields.end(), [&](const auto& f) {
                return f.key == binding.key;
            });

            if (field == fields.end()) {
                throw api::Error(MC_ERROR_UNSUPPORTED);
            }

            return *field;
        }

        void Load(HWND dialog) {
            // Plugins can enable either listener independently. Preserve that
            // configuration until the user explicitly toggles the combined box.
            const bool metadata = std::get<bool>(Field(Metadata).value);
            const bool audio = std::get<bool>(Field(Audio).value);
            CheckDlgButton(dialog, IDC_ALLOW_INCOMING,
                metadata != audio ? BST_INDETERMINATE
                    : metadata    ? BST_CHECKED
                                  : BST_UNCHECKED);

            for (const auto& option : Options) {
                CheckDlgButton(
                    dialog, option.control, std::get<bool>(Field(option).value) ? BST_CHECKED : BST_UNCHECKED);
            }

            for (const auto& number : Numbers) {
                SetDlgItemInt(dialog, number.control, std::get<int32_t>(Field(number).value), FALSE);
            }

            const auto& password = std::get<std::string>(Field(Password).value);
            SetDlgItemTextW(dialog, Password.control, wtl::Wide(password).c_str());
        }

        bool Save(HWND dialog) {
            std::vector<mc_setting_entry> changes;
            auto saveOption = [&](const Binding& option) {
                const auto state = IsDlgButtonChecked(dialog, option.control);
                if (state != BST_INDETERMINATE && (state == BST_CHECKED) != std::get<bool>(Field(option).value)) {
                    changes.push_back(api::Setting(option.key, state == BST_CHECKED));
                }
            };

            saveOption(Metadata);
            saveOption(Audio);
            for (const auto& option : Options) {
                saveOption(option);
            }

            for (const auto& number : Numbers) {
                const auto& field = Field(number);
                const auto value = wtl::DialogUnsigned(dialog, number.control);
                if (!value || *value < field.minimum || *value > field.maximum) {
                    const bool port = number.control == IDC_METADATA_PORT || number.control == IDC_AUDIO_PORT;
                    ShowError(dialog, port ? L"server_invalid_port" : L"server_invalid_count", number.control);
                    return false;
                }

                if (*value != static_cast<UINT>(std::get<int32_t>(field.value))) {
                    changes.push_back(api::Setting(number.key, static_cast<int32_t>(*value)));
                }
            }

            if (IsDlgButtonChecked(dialog, IDC_ALLOW_INCOMING) == BST_CHECKED &&
                GetDlgItemInt(dialog, IDC_METADATA_PORT, nullptr, FALSE) ==
                    GetDlgItemInt(dialog, IDC_AUDIO_PORT, nullptr, FALSE))
            {
                ShowError(dialog, L"server_port_conflict", IDC_AUDIO_PORT);
                return false;
            }

            // The SDK borrows the UTF-8 bytes until the batch write returns.
            const auto password = wtl::Utf8(wtl::DialogText(dialog, Password.control));

            if (password != std::get<std::string>(Field(Password).value)) {
                changes.push_back(api::Setting(Password.key, password));
            }

            if (!changes.empty()) {
                if (api::WritePluginSettings(context, serverprefs::PluginGuid, changes) != MC_OK) {
                    ShowError(dialog, L"server_save_failed");
                    return false;
                }
                pendingApply = true;
            }

            // Applying restarts the listeners. Leave live connections alone on
            // an unchanged form, but allow a retry after a failed restart.
            if (pendingApply && api::ApplyPluginSettings(context, serverprefs::PluginGuid) != MC_OK) {
                ShowError(dialog, L"server_apply_failed");
                if (auto saved = api::ReadPluginSettings(context, serverprefs::PluginGuid)) {
                    fields = std::move(*saved);
                }
                return false;
            }

            return true;
        }
    };

    INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
        try {
            if (message == WM_INITDIALOG) {
                SetWindowLongPtrW(dialog, DWLP_USER, l);
                LocalizeDialog(dialog);
                wtl::ApplyCaptionTheme(dialog);
                DialogLayout::ServerSettings(dialog);
                wtl::CenterDialog(dialog);
                reinterpret_cast<Editor*>(l)->Load(dialog);
                return TRUE;
            }

            if (message == WM_COMMAND && LOWORD(w) == IDC_ALLOW_INCOMING && HIWORD(w) == BN_CLICKED) {
                // Mixed is a display-only state. The first click enables both.
                const bool on = IsDlgButtonChecked(dialog, IDC_ALLOW_INCOMING) == BST_CHECKED;
                CheckDlgButton(dialog, IDC_ALLOW_INCOMING, on ? BST_UNCHECKED : BST_CHECKED);
                return TRUE;
            }

            if (message == WM_COMMAND && LOWORD(w) == IDCANCEL) {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }

            if (message == WM_COMMAND && LOWORD(w) == IDOK) {
                auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(dialog, DWLP_USER));
                if (editor->Save(dialog)) {
                    EndDialog(dialog, IDOK);
                }
                return TRUE;
            }
        }
        catch (const std::exception&) {
            ShowError(dialog, L"server_unavailable");
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }

        return FALSE;
    }
}

void ServerSettings(api::Context& context, HWND parent) {
    try {
        if (auto fields = api::ReadPluginSettings(context, serverprefs::PluginGuid)) {
            Editor editor { context, std::move(*fields) };
            DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SERVER_SETTINGS), parent, DialogProc,
                reinterpret_cast<LPARAM>(&editor));
            return;
        }
    }
    catch (const api::Error&) {
        // An unavailable plugin and a failed settings query both leave no form to edit.
    }

    ShowError(parent, L"server_unavailable");
}
