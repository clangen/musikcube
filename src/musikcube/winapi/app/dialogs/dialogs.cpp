#include "shared/theme/caption-theme.h"
#include "shared/layout/window-placement.h"
#include "app/settings/localization.h"
#include "dialogs.h"
#include "dialog-layout.h"
#include "shared/layout/measure.h"
#include "resources/resources.h"
#include "shared/text/encoding.h"
#include <commctrl.h>
#include <cmath>
#include <musikcore/musikcore.hpp>

namespace api = musik::core::api;
namespace {
    INT_PTR CALLBACK NameProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_INITDIALOG) {
            LocalizeDialog(h);
            wtl::ApplyCaptionTheme(h);
            DialogLayout::Name(h);
            wtl::CenterDialog(h);
            SetWindowLongPtr(h, DWLP_USER, l);
            SetDlgItemTextW(h, IDC_NAME, reinterpret_cast<std::wstring*>(l)->c_str());

            return TRUE;
        }

        if (msg != WM_COMMAND) {
            return FALSE;
        }

        if (LOWORD(w) == IDOK) {
            auto& name = *reinterpret_cast<std::wstring*>(GetWindowLongPtr(h, DWLP_USER));
            int length = GetWindowTextLengthW(GetDlgItem(h, IDC_NAME));

            if (!length) {
                return TRUE;
            }

            name.resize(length + 1);
            GetDlgItemTextW(h, IDC_NAME, name.data(), length + 1);
            name.resize(length);
        }
        else if (LOWORD(w) != IDCANCEL) {
            return FALSE;
        }

        EndDialog(h, LOWORD(w));

        return TRUE;
    }

    struct Audio {
        api::Context& context;
        api::OutputConfiguration output;
        void PopulateOutput(HWND h) {
            output = api::ReadOutputConfiguration(context);
            auto add = [&](int id, const std::string& name, bool selected) {
                auto i = SendDlgItemMessageW(h, id, CB_ADDSTRING, 0, (LPARAM) wtl::Wide(name).c_str());

                if (selected) {
                    SendDlgItemMessage(h, id, CB_SETCURSEL, i, 0);
                }
            };

            SendDlgItemMessage(h, IDC_DRIVER, CB_RESETCONTENT, 0, 0);
            SendDlgItemMessage(h, IDC_DEVICE, CB_RESETCONTENT, 0, 0);

            for (auto& driver : output.drivers) {
                add(IDC_DRIVER, driver, driver == output.selectedDriver);
            }

            for (auto& device : output.devices) {
                add(IDC_DEVICE, device.name, device.id == output.selectedDevice.id);
            }

            wtl::FitComboDropDown(GetDlgItem(h, IDC_DRIVER));
            wtl::FitComboDropDown(GetDlgItem(h, IDC_DEVICE));
        }
    };

    INT_PTR CALLBACK AudioProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* a = reinterpret_cast<Audio*>(GetWindowLongPtr(h, DWLP_USER));
        auto selection = [&](int id) {
            return (int) SendDlgItemMessage(h, id, CB_GETCURSEL, 0, 0);
        };

        try {
            mc_result result = MC_OK;

            if (msg == WM_INITDIALOG) {
                LocalizeDialog(h);
                wtl::ApplyCaptionTheme(h);
                SetWindowLongPtr(h, DWLP_USER, l);
                a = reinterpret_cast<Audio*>(l);

                a->PopulateOutput(h);

                for (auto label : { L"gapless", L"crossfade" }) {
                    SendDlgItemMessageW(h, IDC_TRANSPORT, CB_ADDSTRING, 0, (LPARAM) Localize(label).c_str());
                }

                SendDlgItemMessageW(h, IDC_TRANSPORT, CB_SETCURSEL, a->output.transport, 0);

                for (auto label : { L"off", L"track", L"album" }) {
                    SendDlgItemMessageW(h, IDC_REPLAY_GAIN, CB_ADDSTRING, 0, (LPARAM) Localize(label).c_str());
                }

                mc_playback_gain_settings settings {};
                result = mc_playback_get_gain_settings(&settings);
                SendDlgItemMessageW(h, IDC_REPLAY_GAIN, CB_SETCURSEL, settings.replay_gain, 0);
                wchar_t preamp[32] {};
                swprintf_s(preamp, L"%.2f", settings.preamp_db);
                SetDlgItemTextW(h, IDC_PREAMP, preamp);
                DialogLayout::Audio(h);
                wtl::CenterDialog(h);
            }
            else if (msg == WM_COMMAND && a) {
                int id = LOWORD(w);

                if (id == IDOK || id == IDCANCEL) {
                    EndDialog(h, id);
                }
                else if (id == IDC_SET_PREAMP) {
                    wchar_t text[64] {};
                    GetDlgItemTextW(h, IDC_PREAMP, text, 64);
                    wchar_t* end = nullptr;
                    double gain = wcstod(text, &end);

                    if (end == text || *end || !std::isfinite(gain)) {
                        throw std::runtime_error("Enter a valid preamp gain in dB.");
                    }

                    result = mc_playback_set_preamp(gain);
                }
                else if (id == IDC_ENABLE) {
                    EqualizerSettings(a->context, h);
                }
                else if (HIWORD(w) == CBN_SELCHANGE && selection(id) >= 0) {
                    int i = selection(id);

                    if (id == IDC_TRANSPORT) {
                        result = api::SetOutputTransport(static_cast<mc_output_transport>(i));

                        if (result == MC_OK) {
                            result = api::ReloadOutput(a->context);
                        }
                    }

                    if (id == IDC_REPLAY_GAIN) {
                        result = api::SetReplayGain(static_cast<mc_replay_gain_mode>(i));
                    }

                    if (id == IDC_DRIVER) {
                        result = api::SelectOutputDriver(a->context, a->output.drivers.at(i));

                        if (result == MC_OK) {
                            result = api::ReloadOutput(a->context);
                        }

                        a->PopulateOutput(h);
                    }

                    if (id == IDC_DEVICE) {
                        result =
                            api::SelectOutputDevice(a->context, a->output.selectedDriver, a->output.devices.at(i).id);
                        if (result == MC_OK) {
                            result = api::ReloadOutput(a->context);
                        }

                        a->PopulateOutput(h);
                    }
                }
            }
            else {
                return FALSE;
            }

            if (result != MC_OK) {
                throw api::Error(result);
            }
        }
        catch (const std::exception& error) {
            MessageBoxA(h, error.what(), "Audio settings", MB_ICONERROR);
        }

        return TRUE;
    }
}

std::optional<std::wstring> PlaylistName(HWND parent, std::wstring initial) {
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_NAME), parent, NameProc, (LPARAM) &initial) ==
        IDOK)
    {
        return initial;
    }

    return {};
}

void AudioSettings(api::Context& context, HWND parent) {
    Audio audio { context };
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_AUDIO), parent, AudioProc, (LPARAM) &audio);
}
