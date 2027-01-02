#include "shared/theme/caption-theme.h"
#include "shared/layout/child-layout.h"
#include "shared/layout/window-placement.h"
#include "app/settings/localization.h"
#include "shared/theme/theme.h"
#include "app/dialogs/dialogs.h"
#include "app/dialogs/dialog-layout.h"
#include "shared/layout/measure.h"
#include "shared/layout/display-scale.h"
#include "resources/resources.h"
#include "shared/controls/slider.h"
#include "shared/controls/label.h"
#include <musikcore/equalizer.hpp>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>

namespace api = musik::core::api;
namespace {
    constexpr UINT RefreshBandLayout = WM_APP + 1;
    constexpr int Slider = 3200;
    constexpr int Readout = 3300;
    constexpr int Frequency = 3400;

    // The vertical trackbar counts down from +20 dB in tenths of a dB.
    // Keep the same units when applying a preset and reading a drag.
    constexpr int StepsPerDb = 10;
    constexpr int UnityPosition = 20 * StepsPerDb;
    constexpr int GainRange = 2 * UnityPosition;
    constexpr int HertzPerKHz = 1000;

    constexpr wchar_t LowestGain[] = L"-20.0";
    constexpr int MinimumSliderHeight = 36;
    constexpr int ControlGap = 8;
    constexpr int ReadoutGap = 4;

    struct EqualizerDialog {
        explicit EqualizerDialog(api::Context& context)
        : context(context)
        , state(api::ReadEqualizer(context)) {}

        api::Context& context;
        std::optional<mc_equalizer_state> state;
        bool owned = false;
        HWND tooltip = nullptr;
        wchar_t tooltipText[80] {};
        int measuredDpi = 0;
        int frequencyWidth = 0;
        int gainWidth = 0;
        int presetWidth = 0;
        int enableWidth = 0;
        int resetWidth = 0;
        int labelHeight = 0;
        int buttonHeight = 0;
        int gap = 0;
        int sliderHeight = 0;

        void Measure(HWND dialog) {
            const int dpi = GetDpiForWindow(dialog);
            if (dpi == this->measuredDpi || !this->state) {
                return;
            }

            const wtl::DisplayScale scale(dpi);
            this->gap = scale.Pixels(ControlGap);
            this->sliderHeight = scale.Pixels(MinimumSliderHeight);
            this->frequencyWidth = 0;
            this->labelHeight = 0;
            for (int i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
                const auto size = wtl::TextMetrics(GetDlgItem(dialog, Frequency + i)).Caption();
                this->frequencyWidth = std::max<int>(this->frequencyWidth, size.cx + this->gap);
                this->labelHeight = std::max<int>(this->labelHeight, size.cy);
            }
            this->gainWidth = wtl::TextMetrics(dialog).Width(LowestGain) + scale.Pixels(ReadoutGap);
            const auto combo = GetDlgItem(dialog, IDC_EQ_PRESET);
            RECT box {};
            GetWindowRect(combo, &box);
            this->buttonHeight = std::max<int>(box.bottom - box.top, this->labelHeight + this->gap);
            this->presetWidth = wtl::FitComboDropDown(combo);
            this->enableWidth = wtl::ButtonWidth(GetDlgItem(dialog, IDC_ENABLE));
            this->resetWidth = wtl::ButtonWidth(GetDlgItem(dialog, IDC_EQ_RESET));
            this->measuredDpi = dpi;
        }
    };

    HWND BandControl(HWND dialog, LPCWSTR type, LPCWSTR label, DWORD style, int id) {
        HWND control = CreateWindowExW(0, type, label, WS_VISIBLE | WS_CHILD | style, 0, 0, 0, 0, dialog,
            (HMENU) (INT_PTR) id, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, SendMessageW(dialog, WM_GETFONT, 0, 0), FALSE);
        if ((GetWindowLongPtrW(dialog, GWL_STYLE) & WS_CHILD) && !lstrcmpiW(type, L"STATIC")) {
            wtl::Label::Attach(control);
        }

        return control;
    }

    void ShowGain(HWND dialog, int i, double db) {
        wchar_t text[20] {};
        swprintf_s(text, L"%.1f", db);
        SetDlgItemTextW(dialog, Readout + i, text);
        SendDlgItemMessageW(dialog, Slider + i, TBM_SETPOS, TRUE, UnityPosition - std::lround(db * StepsPerDb));
    }

    struct Preset {
        const wchar_t* key;
        std::array<double, 5> gains;
    };

    // Curves are specified in dB at 60, 250, 1000, 4000 and 16000 Hz.
    constexpr std::array<double, 5> PresetFrequencies { 60, 250, 1000, 4000, 16000 };
    constexpr Preset Presets[] {
        { L"eq_preset_flat", { 0, 0, 0, 0, 0 } },
        { L"eq_preset_bass_boost", { 6, 3, 0, 0, 0 } },
        { L"eq_preset_treble_boost", { 0, 0, 0, 3, 6 } },
        { L"eq_preset_vocal", { -3, -1, 3, 4, -1 } },
        { L"eq_preset_rock", { 5, 2, -2, 2, 4 } },
        { L"eq_preset_jazz", { 3, 1, -1, 2, 3 } },
    };

    api::EqualizerGains PresetGains(const mc_equalizer_state& state, const Preset& preset) {
        api::EqualizerGains gains {};

        for (size_t i = 0; i < gains.size(); ++i) {
            const double frequency =
                std::clamp(double(state.bands[i].frequency), PresetFrequencies.front(), PresetFrequencies.back());
            auto upper = std::lower_bound(PresetFrequencies.begin() + 1, PresetFrequencies.end(), frequency);
            const size_t hi = upper - PresetFrequencies.begin();
            const double lower = PresetFrequencies[hi - 1];
            const double fraction = std::log(frequency / lower) / std::log(*upper / lower);
            const double gain = preset.gains[hi - 1] + fraction * (preset.gains[hi] - preset.gains[hi - 1]);
            gains[i] = std::round(gain * StepsPerDb) / StepsPerDb;
        }

        return gains;
    }

    void SelectMatchingPreset(HWND dialog, const mc_equalizer_state& state) {
        size_t index = 0;

        for (const auto& preset : Presets) {
            ++index;
            const auto gains = PresetGains(state, preset);
            bool matches = true;

            for (size_t i = 0; i < gains.size(); ++i) {
                if (std::abs(gains[i] - state.bands[i].gain) > 0.01) {
                    matches = false;
                    break;
                }
            }

            if (matches) {
                SendDlgItemMessageW(dialog, IDC_EQ_PRESET, CB_SETCURSEL, index, 0);
                return;
            }
        }

        SendDlgItemMessageW(dialog, IDC_EQ_PRESET, CB_SETCURSEL, 0, 0);
    }

    void ArrangeModalBands(HWND dialog, EqualizerDialog& data) {
        data.Measure(dialog);
        const int band = std::max(data.gainWidth, data.frequencyWidth);
        DialogLayout::Equalizer(dialog, band * MC_EQUALIZER_BAND_COUNT);

        /* the top and bottom rows still follow the dialog template. divide
        the space between its margins evenly, including rounding at higher dpi. */
        RECT bounds {};
        GetClientRect(dialog, &bounds);
        RECT rows { 7, 28, 0, 101 };
        MapDialogRect(dialog, &rows);
        const int width = bounds.right - 2 * rows.left;
        const int top = rows.top + data.labelHeight;
        const int bottom = rows.bottom - data.labelHeight;
        wtl::ChildLayout layout(dialog);
        for (int i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
            const int left = rows.left + width * i / MC_EQUALIZER_BAND_COUNT;
            const int right = rows.left + width * (i + 1) / MC_EQUALIZER_BAND_COUNT;
            layout.Place(GetDlgItem(dialog, Frequency + i), left, rows.top, right - left, data.labelHeight);
            layout.Place(GetDlgItem(dialog, Slider + i), left, top, right - left, bottom - top);
            layout.Place(GetDlgItem(dialog, Readout + i), left, bottom, right - left, data.labelHeight);
        }
        layout.Apply();
    }

    INT_PTR CALLBACK EqualizerProc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
        auto* data = reinterpret_cast<EqualizerDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        auto* state = data && data->state ? &*data->state : nullptr;

        if (message == WM_INITDIALOG) {
            LocalizeDialog(dialog);

            wtl::ApplyCaptionTheme(dialog);
            data = reinterpret_cast<EqualizerDialog*>(l);
            SetWindowLongPtrW(dialog, DWLP_USER, l);
            state = data && data->state ? &*data->state : nullptr;
            EnableWindow(GetDlgItem(dialog, IDC_ENABLE), state != nullptr);
            EnableWindow(GetDlgItem(dialog, IDC_EQ_PRESET), state != nullptr);

            if (!state) {
                EnableWindow(GetDlgItem(dialog, IDC_EQ_RESET), FALSE);
                SetDlgItemTextW(dialog, IDC_ENABLE, L"Equalizer unavailable");

                if (!(GetWindowLongPtrW(dialog, GWL_STYLE) & WS_CHILD)) {
                    DialogLayout::Equalizer(dialog);
                    wtl::CenterDialog(dialog);
                }
                return TRUE;
            }

            CheckDlgButton(dialog, IDC_ENABLE, state->enabled);
            auto addPreset = [&](const wchar_t* key) {
                const auto label = Localize(key);
                SendDlgItemMessageW(dialog, IDC_EQ_PRESET, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            };

            addPreset(L"eq_preset_custom");

            for (const auto& preset : Presets) {
                addPreset(preset.key);
            }

            SelectMatchingPreset(dialog, *state);
            data->tooltip =
                CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP, CW_USEDEFAULT,
                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, dialog, nullptr, GetModuleHandleW(nullptr), nullptr);
            for (int i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
                const auto& band = state->bands[i];
                wchar_t frequency[24] {};

                if (band.frequency >= HertzPerKHz) {
                    swprintf_s(frequency, L"%.3gk", double(band.frequency) / HertzPerKHz);
                }
                else {
                    swprintf_s(frequency, L"%u", band.frequency);
                }

                BandControl(dialog, L"STATIC", frequency, SS_CENTER, Frequency + i);
                auto name = std::to_wstring(band.frequency) + L" Hz gain";
                HWND slider =
                    BandControl(dialog, TRACKBAR_CLASSW, name.c_str(), TBS_VERT | TBS_NOTICKS | WS_TABSTOP, Slider + i);
                SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELONG(0, GainRange));
                wtl::Slider::Attach(slider);

                if (data->tooltip) {
                    TOOLINFOW tool { sizeof(tool) };
                    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                    tool.hwnd = dialog;
                    tool.uId = reinterpret_cast<UINT_PTR>(slider);
                    tool.lpszText = LPSTR_TEXTCALLBACKW;
                    SendMessageW(data->tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
                }

                SendMessageW(slider, TBM_SETPAGESIZE, 0, StepsPerDb);
                BandControl(dialog, L"STATIC", L"", SS_CENTER, Readout + i);
                ShowGain(dialog, i, band.gain);
            }

            if (!(GetWindowLongPtrW(dialog, GWL_STYLE) & WS_CHILD)) {
                ArrangeModalBands(dialog, *data);
                wtl::CenterDialog(dialog);
            }
            else {
                SendMessageW(dialog, RefreshBandLayout, 0, 0);
            }

            return TRUE;
        }

        if (message == WM_NCDESTROY && data && data->owned) {
            SetWindowLongPtrW(dialog, DWLP_USER, 0);
            delete data;

            return FALSE;
        }

        if (message == WM_DPICHANGED_AFTERPARENT && state) {
            // Dialog fonts can change after the parent's first resize.
            data->measuredDpi = 0;
            PostMessageW(dialog, RefreshBandLayout, 0, 0);
            return FALSE;
        }

        if ((message == WM_SIZE || message == RefreshBandLayout) && state &&
            (GetWindowLongPtrW(dialog, GWL_STYLE) & WS_CHILD))
        {
            RECT bounds {};
            GetClientRect(dialog, &bounds);
            data->Measure(dialog);
            const int padding = data->gap;
            const int buttonHeight = data->buttonHeight;
            const int width = std::max(0L, bounds.right);
            const int innerWidth = std::max(0, width - padding * 2);
            const int label = data->labelHeight;
            const int bandWidth = width / MC_EQUALIZER_BAND_COUNT;

            /* only stack the controls once the localized row stops fitting. */
            const bool stacked = innerWidth < data->enableWidth + data->presetWidth + data->resetWidth + 2 * padding;
            const int buttonWidth = std::min(data->resetWidth, std::max(0, innerWidth - padding));
            const int enableWidth = stacked ? innerWidth : data->enableWidth;
            const int presetLeft = stacked ? padding : padding * 2 + enableWidth;
            const int presetWidth = std::max(0, width - presetLeft - buttonWidth - padding * 2);
            const int controlTop = stacked ? padding * 2 + buttonHeight : padding;
            const int top = controlTop + buttonHeight + padding;

            int frequencyWidth = data->frequencyWidth;
            // Keep the slider for every band. When labels no longer fit,
            // display one centered frequency per group of adjacent bands.
            int frequencyStep = std::max(1, (frequencyWidth + std::max(1, bandWidth) - 1) / std::max(1, bandWidth));
            /* preserve the drag range before spending height on optional text. */
            const int spare = bounds.bottom - top - data->sliderHeight;
            const bool showFrequencies = spare >= label;
            const bool showReadouts = bandWidth >= data->gainWidth && spare >= 2 * label;
            int frequencyHeight = showFrequencies ? label : 0;
            int readoutHeight = showReadouts ? label : 0;
            int sliderHeight = std::max(0, int(bounds.bottom) - top - frequencyHeight - readoutHeight);
            using wtl::Visibility;
            wtl::ChildLayout layout(dialog);
            layout.Place(
                GetDlgItem(dialog, IDC_ENABLE), padding, padding, enableWidth, buttonHeight, Visibility::Visible);
            HWND combo = GetDlgItem(dialog, IDC_EQ_PRESET);
            RECT comboBounds {};
            GetWindowRect(combo, &comboBounds);
            const int comboHeight = comboBounds.bottom - comboBounds.top;
            const int comboWidth = std::min(presetWidth, data->presetWidth);
            layout.Place(combo, width - buttonWidth - padding * 2 - comboWidth,
                controlTop + (buttonHeight - comboHeight) / 2, comboWidth, comboHeight, Visibility::Visible);
            layout.Place(GetDlgItem(dialog, IDC_EQ_RESET), width - buttonWidth - padding, controlTop, buttonWidth,
                buttonHeight, Visibility::Visible);
            for (int i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
                int left = width * i / MC_EQUALIZER_BAND_COUNT;
                int right = width * (i + 1) / MC_EQUALIZER_BAND_COUNT;
                int columnWidth = right - left;
                int labelWidth = std::min(width, frequencyWidth);
                int labelLeft = std::clamp((left + right - labelWidth) / 2, 0, width - labelWidth);
                const bool showFrequency = showFrequencies && i % frequencyStep == frequencyStep / 2;
                layout.Place(GetDlgItem(dialog, Frequency + i), labelLeft, top, labelWidth, label,
                    showFrequency ? Visibility::Visible : Visibility::Invisible);
                layout.Place(GetDlgItem(dialog, Slider + i), left, top + frequencyHeight, columnWidth, sliderHeight,
                    columnWidth > 0 && sliderHeight > 0 ? Visibility::Visible : Visibility::Invisible);
                layout.Place(GetDlgItem(dialog, Readout + i), left, top + frequencyHeight + sliderHeight, columnWidth,
                    label, showReadouts ? Visibility::Visible : Visibility::Invisible);
            }

            layout.Apply();

            return TRUE;
        }

        if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC) {
            auto dc = reinterpret_cast<HDC>(w);
            SetBkColor(dc, wtl::Theme::Current().background);
            SetTextColor(dc, wtl::Theme::Current().foreground);
            SetDCBrushColor(dc, wtl::Theme::Current().background);

            return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
        }

        if (message == WM_NOTIFY) {
            auto* header = reinterpret_cast<NMHDR*>(l);

            if (data && state && header->hwndFrom == data->tooltip && header->code == TTN_GETDISPINFOW) {
                auto* info = reinterpret_cast<NMTTDISPINFOW*>(l);
                int band = GetDlgCtrlID(reinterpret_cast<HWND>(info->hdr.idFrom)) - Slider;

                if (band >= 0 && band < MC_EQUALIZER_BAND_COUNT) {
                    swprintf_s(
                        data->tooltipText, L"%u Hz: %.1f dB", state->bands[band].frequency, state->bands[band].gain);
                    info->lpszText = data->tooltipText;

                    return TRUE;
                }
            }

            if (header->code == NM_CUSTOMDRAW && header->idFrom >= Slider &&
                header->idFrom < Slider + MC_EQUALIZER_BAND_COUNT)
            {
                auto result = wtl::Slider::Draw(*reinterpret_cast<NMCUSTOMDRAW*>(l), true);
                SetWindowLongPtrW(dialog, DWLP_MSGRESULT, result);

                return TRUE;
            }
        }

        if (message == WM_COMMAND) {
            int id = LOWORD(w);

            if (id == IDOK || id == IDCANCEL) {
                EndDialog(dialog, id);

                return TRUE;
            }

            if (state && (id == IDC_EQ_RESET || (id == IDC_EQ_PRESET && HIWORD(w) == CBN_SELCHANGE))) {
                const auto selected =
                    id == IDC_EQ_RESET ? 1 : SendDlgItemMessageW(dialog, IDC_EQ_PRESET, CB_GETCURSEL, 0, 0);

                if (selected > 0 && selected <= static_cast<LRESULT>(std::size(Presets))) {
                    const auto gains = PresetGains(*state, Presets[selected - 1]);

                    if (api::SetEqualizerGains(data->context, gains) == MC_OK) {
                        for (int i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
                            state->bands[i].gain = gains[i];
                            ShowGain(dialog, i, gains[i]);
                        }
                    }
                }

                SelectMatchingPreset(dialog, *state);

                return TRUE;
            }

            if (id == IDC_ENABLE && state) {
                bool enabled = IsDlgButtonChecked(dialog, id) == BST_CHECKED;

                if (api::SetEqualizerEnabled(data->context, enabled) == MC_OK) {
                    state->enabled = enabled;
                }

                CheckDlgButton(dialog, id, state->enabled);

                return TRUE;
            }
        }
        else if (message == WM_VSCROLL && state && l) {
            int i = GetDlgCtrlID((HWND) l) - Slider;

            if (i < 0 || i >= MC_EQUALIZER_BAND_COUNT) {
                return FALSE;
            }

            api::EqualizerGains gains {};

            for (size_t j = 0; j < gains.size(); ++j) {
                gains[j] = state->bands[j].gain;
            }

            const auto position = int(SendMessageW((HWND) l, TBM_GETPOS, 0, 0));
            gains[i] = double(UnityPosition - position) / StepsPerDb;

            if (api::SetEqualizerGains(data->context, gains) == MC_OK) {
                state->bands[i].gain = gains[i];
            }

            SelectMatchingPreset(dialog, *state);
            ShowGain(dialog, i, state->bands[i].gain);
            InvalidateRect((HWND) l, nullptr, FALSE);

            return TRUE;
        }

        return FALSE;
    }
}

void EqualizerSettings(api::Context& context, HWND parent) {
    EqualizerDialog data(context);
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_EQUALIZER), parent, EqualizerProc, (LPARAM) &data);
}

SIZE EqualizerMinimum(HWND dialog) {
    auto* data = reinterpret_cast<EqualizerDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (!data || !data->state) {
        return {};
    }

    /* measure the two-row layout so a narrow side pane can still show
    the complete preset, reset button and all eighteen sliders. */
    data->Measure(dialog);
    const int row = std::max(data->enableWidth, data->presetWidth + data->gap + data->resetWidth);
    return { row + 2 * data->gap, 2 * data->buttonHeight + 3 * data->gap + data->sliderHeight };
}

HWND CreateDockedEqualizer(api::Context& context, HWND parent) {
    auto data = std::make_unique<EqualizerDialog>(context);
    HWND window = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_DOCKED_EQUALIZER), parent,
        EqualizerProc, reinterpret_cast<LPARAM>(data.get()));
    if (window) {
        data->owned = true;
        data.release();
    }

    return window;
}
