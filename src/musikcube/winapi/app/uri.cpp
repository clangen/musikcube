#include "resources/resources.h"
#include "app/dialogs/dialog-layout.h"
#include "shared/theme/caption-theme.h"
#include "shared/layout/window-placement.h"
#include "app/settings/localization.h"
#include "shared/controls/slider.h"
#include <windows.h>
#include <commctrl.h>
#include <filesystem>
#include <musikcore/player.hpp>
#include "shared/text/encoding.h"

namespace api = musik::core::api;
namespace {
    constexpr UINT PlayerChanged = WM_APP + 1;
    constexpr int SeekSteps = 1000;

    struct PlayerDialog {
        std::wstring source;
        std::unique_ptr<api::Context> context;
        std::unique_ptr<api::Player> player;
        api::Listener stateListener;

        void Init(HWND h) {
            wchar_t dll[32768] {};

            if (!GetModuleFileNameW(GetModuleHandleW(L"musikcore.dll"), dll, 32768)) {
                throw std::runtime_error("Cannot locate musikcore.dll");
            }

            auto plugins = (std::filesystem::path(dll).parent_path() / L"plugins").u8string();
            mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
            options.services = MC_SERVICE_PLUGINS;
            options.plugin_directory = plugins.c_str();
            options.wakeup = [](void* user) {
                PostMessage((HWND) user, PlayerChanged, 0, 0);
            };

            options.wakeup_user_data = h;
            context = std::make_unique<api::Context>(options);
            player = std::make_unique<api::Player>(*context);
            stateListener = player->RegisterListener([h](const mc_player_event& notification) {
                if (notification.type != MC_PLAYER_STATE_CHANGED) {
                    return;
                }

                const auto& snapshot = notification.payload.snapshot;
                const wchar_t* states[] = { L"Stopped", L"Buffering", L"Playing", L"Paused", L"Finished", L"Failed" };
                SetDlgItemTextW(
                    h, IDC_URI_STATUS, snapshot.state <= MC_PLAYER_FAILED ? states[snapshot.state] : L"Unknown");

                if (GetCapture() != GetDlgItem(h, IDC_URI_POSITION)) {
                    SendDlgItemMessage(h, IDC_URI_POSITION, TBM_SETPOS, TRUE,
                        snapshot.duration > 0 ? (int) (SeekSteps * snapshot.position / snapshot.duration) : 0);
                }
            });
            SetDlgItemTextW(h, IDC_URI_SOURCE, source.c_str());
            SendDlgItemMessage(h, IDC_URI_POSITION, TBM_SETRANGE, TRUE, MAKELONG(0, SeekSteps));
            wtl::Slider::Attach(GetDlgItem(h, IDC_URI_POSITION));
            auto result = player->Play(wtl::Utf8(source));

            if (result != MC_OK) {
                throw api::Error(result);
            }
        }
    };

    INT_PTR CALLBACK Proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* state = reinterpret_cast<PlayerDialog*>(GetWindowLongPtr(h, DWLP_USER));

        try {
            if (msg == WM_INITDIALOG) {
                LocalizeDialog(h);
                DialogLayout::Uri(h);
                wtl::ApplyCaptionTheme(h);
                wtl::CenterDialog(h);
                SetWindowLongPtr(h, DWLP_USER, l);
                reinterpret_cast<PlayerDialog*>(l)->Init(h);

                return TRUE;
            }

            if (!state || !state->player) {
                return FALSE;
            }

            mc_result r = MC_OK;

            if (msg == PlayerChanged) {
                r = state->context->Dispatch();
            }
            else if (msg == WM_NOTIFY) {
                auto* header = reinterpret_cast<NMHDR*>(l);

                if (header->idFrom == IDC_URI_POSITION && header->code == NM_CUSTOMDRAW) {
                    SetWindowLongPtrW(h, DWLP_MSGRESULT, wtl::Slider::Draw(*reinterpret_cast<NMCUSTOMDRAW*>(l)));

                    return TRUE;
                }

                return FALSE;
            }
            else if (msg == WM_HSCROLL) {
                auto snapshot = state->player->Snapshot();

                if (snapshot.duration > 0) {
                    r = state->player->Seek(snapshot.duration *
                        SendDlgItemMessage(h, IDC_URI_POSITION, TBM_GETPOS, 0, 0) / double(SeekSteps));
                }
            }
            else if (msg == WM_COMMAND) {
                switch (LOWORD(w)) {
                    case IDCANCEL:
                        EndDialog(h, 0);
                        break;
                    case IDC_URI_PLAY: {
                        std::wstring input(GetWindowTextLengthW(GetDlgItem(h, IDC_URI_SOURCE)) + 1, 0);
                        input.resize(GetDlgItemTextW(h, IDC_URI_SOURCE, input.data(), (int) input.size()));
                        r = state->player->Play(wtl::Utf8(input));
                        break;
                    }

                    case IDC_URI_PAUSE:
                        r = state->player->Snapshot().state == MC_PLAYER_PAUSED ? state->player->Resume()
                                                                                : state->player->Pause();
                        break;
                    case IDC_URI_STOP:
                        r = state->player->Stop();
                        break;
                }
            }
            else {
                return FALSE;
            }

            if (r != MC_OK) {
                throw api::Error(r);
            }
        }
        catch (const std::exception& e) {
            MessageBoxA(h, e.what(), "musikcube player", MB_ICONERROR);

            if (msg == WM_INITDIALOG) {
                EndDialog(h, 1);
            }
        }

        return TRUE;
    }
}

int RunUri(std::wstring source) {
    PlayerDialog state { std::move(source) };

    return (int) DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_URI), nullptr, Proc, (LPARAM) &state);
}
