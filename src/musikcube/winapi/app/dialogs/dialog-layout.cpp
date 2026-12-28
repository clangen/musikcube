#include "dialog-layout.h"
#include "resources/resources.h"
#include "shared/layout/child-layout.h"
#include "shared/layout/measure.h"
#include <algorithm>

namespace DialogLayout {
    namespace {
        /* keep the template's vertical alignment and native control heights.
        the translated captions determine where each column begins. */
        RECT Bounds(HWND dialog, int id) {
            RECT rect {};
            GetWindowRect(GetDlgItem(dialog, id), &rect);
            MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&rect), 2);
            return rect;
        }

        int Width(HWND dialog, int id) {
            const auto box = Bounds(dialog, id);
            return box.right - box.left;
        }

        void Place(wtl::ChildLayout& layout, int id, int left, int width, int shift = 0) {
            const auto rect = Bounds(layout.Parent(), id);
            layout.Place(GetDlgItem(layout.Parent(), id), left, rect.top + shift, width, rect.bottom - rect.top);
        }

        int Button(HWND dialog, int id) {
            return std::max(Width(dialog, id), wtl::ButtonWidth(GetDlgItem(dialog, id)));
        }

        template<size_t Count> int PlaceButtons(wtl::ChildLayout& layout, const int (&buttons)[Count]) {
            static_assert(Count >= 2);
            const auto dialog = layout.Parent();
            const auto first = Bounds(dialog, buttons[0]);
            const int gap = Bounds(dialog, buttons[1]).left - first.right;
            int left = first.left;
            for (int id : buttons) {
                const int width = Button(dialog, id);
                Place(layout, id, left, width);
                left += width + gap;
            }
            return left;
        }

        void Grow(HWND dialog, int width, int height = 0) {
            if (width || height) {
                RECT outer {};
                GetWindowRect(dialog, &outer);
                SetWindowPos(dialog, nullptr, 0, 0, outer.right - outer.left + width, outer.bottom - outer.top + height,
                    SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
            }
        }
    }

    void Audio(HWND dialog) {
        const int margin = Bounds(dialog, IDC_DRIVER_LABEL).left;
        const int gap = Bounds(dialog, IDC_SET_PREAMP).left - Bounds(dialog, IDC_PREAMP).right;
        const int row = Bounds(dialog, IDC_DEVICE).top - Bounds(dialog, IDC_DRIVER).top;
        const int mode = wtl::FitComboDropDown(GetDlgItem(dialog, IDC_TRANSPORT));
        const int gain = wtl::FitComboDropDown(GetDlgItem(dialog, IDC_REPLAY_GAIN));
        const int gainLabel = wtl::CaptionWidth(GetDlgItem(dialog, IDC_GAIN_MODE_LABEL));
        const int edit = Width(dialog, IDC_PREAMP);
        const int set = Button(dialog, IDC_SET_PREAMP);
        const int equalizer = Button(dialog, IDC_ENABLE);
        const int close = Button(dialog, IDOK);

        constexpr int labels[] { IDC_DRIVER_LABEL, IDC_DEVICE_LABEL, IDC_TRANSPORT_LABEL, IDC_PREAMP_LABEL };
        int label = 0;
        for (int id : labels) {
            label = std::max(label, wtl::CaptionWidth(GetDlgItem(dialog, id)));
        }

        RECT client {};
        GetClientRect(dialog, &client);
        const int originalRight = client.right - margin;
        const int input = margin + label + gap;
        const bool stack = input + mode + gainLabel + gain + 3 * gap > originalRight;
        if (stack) {
            label = std::max(label, gainLabel);
        }

        /* an unusually long label can leave too little space even with
        replay gain on its own row. grow only enough for the widest row. */
        const int start = margin + label + gap;
        const int required = std::max({ mode, gain, edit + set + equalizer + 2 * gap });
        const int right = std::max(originalRight, start + required);
        const int extra = stack ? row : 0;
        Grow(dialog, right - originalRight, extra);

        wtl::ChildLayout layout(dialog);
        for (int id : labels) {
            Place(layout, id, margin, label, id == IDC_PREAMP_LABEL ? extra : 0);
        }
        for (int id : { IDC_DRIVER, IDC_DEVICE }) {
            Place(layout, id, start, right - start);
        }

        const int spare = right - input - mode - gainLabel - gain - 3 * gap;
        const int modeWidth = stack ? right - start : mode + spare / 2;
        const int gainLeft = stack ? margin : start + modeWidth + 2 * gap;
        const int gainInput = stack ? start : gainLeft + gainLabel + gap;
        Place(layout, IDC_TRANSPORT, start, modeWidth);
        Place(layout, IDC_GAIN_MODE_LABEL, gainLeft, stack ? label : gainLabel, extra);
        Place(layout, IDC_REPLAY_GAIN, gainInput, right - gainInput, extra);
        Place(layout, IDC_PREAMP, start, edit, extra);
        Place(layout, IDC_SET_PREAMP, start + edit + gap, set, extra);
        Place(layout, IDC_ENABLE, right - equalizer, equalizer, extra);
        Place(layout, IDOK, right - close, close, extra);
        layout.Apply();
    }

    void Folders(HWND dialog) {
        wtl::ChildLayout layout(dialog);
        const auto list = Bounds(dialog, IDC_FOLDER_LIST);
        const int left = PlaceButtons(layout, { IDC_ADD_FOLDER, IDC_REMOVE_FOLDER, IDC_SCAN_FOLDERS, IDC_STOP_SCAN });
        const int close = Button(dialog, IDOK);
        const int right = std::max<int>(list.right, left + close);
        if (right > list.right) {
            Grow(dialog, right - list.right);
            Place(layout, IDC_FOLDER_LIST, list.left, right - list.left);
        }
        Place(layout, IDOK, right - close, close);
        layout.Apply();
    }

    void Uri(HWND dialog) {
        wtl::ChildLayout layout(dialog);
        const auto source = Bounds(dialog, IDC_URI_SOURCE);
        const int left = PlaceButtons(layout, { IDC_URI_PLAY, IDC_URI_PAUSE, IDC_URI_STOP });
        const int status = wtl::CaptionWidth(GetDlgItem(dialog, IDC_URI_STATUS));
        const int right = std::max<int>(source.right, left + status);
        if (right > source.right) {
            Grow(dialog, right - source.right);
            for (int id : { IDC_URI_SOURCE, IDC_URI_POSITION }) {
                Place(layout, id, source.left, right - source.left);
            }
        }
        const int close = Button(dialog, IDCANCEL);
        Place(layout, IDCANCEL, right - close, close);
        Place(layout, IDC_URI_STATUS, left, right - left);
        layout.Apply();
    }

    void Message(HWND dialog, const std::wstring& text) {
        const auto message = GetDlgItem(dialog, IDC_MESSAGE);
        SetWindowTextW(message, text.c_str());
        const auto area = Bounds(dialog, IDC_MESSAGE);
        const int width = area.right - area.left;
        const wtl::TextMetrics metrics(message);
        const int height = metrics.Caption(width).cy;
        const auto style = GetWindowLongPtrW(message, GWL_STYLE);
        const auto aligned = height <= metrics.Caption().cy ? style | SS_CENTERIMAGE : style & ~SS_CENTERIMAGE;
        if (style != aligned) {
            SetWindowLongPtrW(message, GWL_STYLE, aligned);
            InvalidateRect(message, nullptr, TRUE);
        }

        /* the footer already has room for two lines. grow it only for
        longer diagnostics, keeping the buttons still as the count updates. */
        if (height > area.bottom - area.top) {
            RECT outer {};
            GetWindowRect(dialog, &outer);
            MONITORINFO monitor { sizeof(monitor) };
            GetMonitorInfoW(MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST), &monitor);
            const auto& work = monitor.rcWork;
            const int current = outer.bottom - outer.top;
            const int extra = std::min<int>(height - (area.bottom - area.top), work.bottom - work.top - current);
            if (extra > 0) {
                const int top = std::min<int>(outer.top, work.bottom - current - extra);
                SetWindowPos(dialog, nullptr, outer.left, top, outer.right - outer.left, current + extra,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                SetWindowPos(message, nullptr, 0, 0, width, area.bottom - area.top + extra,
                    SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }

    void Equalizer(HWND dialog) {
        const auto enable = Bounds(dialog, IDC_ENABLE);
        const auto units = Bounds(dialog, IDC_GAIN_UNITS);
        const auto reset = Bounds(dialog, IDC_EQ_RESET);
        const auto preset = Bounds(dialog, IDC_EQ_PRESET);
        const int gap = enable.left;
        const int right = units.right -
            std::max(Width(dialog, IDC_GAIN_UNITS), wtl::CaptionWidth(GetDlgItem(dialog, IDC_GAIN_UNITS))) - gap;
        const int resetWidth = Button(dialog, IDC_EQ_RESET);
        const int enableWidth = wtl::ButtonWidth(GetDlgItem(dialog, IDC_ENABLE));
        /* the list can open wider than the preset control. keep the
        checkbox readable even when a preset has an unusually long name. */
        const int available = right - resetWidth - 2 * gap - enable.left - enableWidth;
        const int comboWidth = std::min(available, wtl::FitComboDropDown(GetDlgItem(dialog, IDC_EQ_PRESET)));
        const int comboLeft = right - resetWidth - gap - comboWidth;
        const int shift = (reset.top + reset.bottom - preset.top - preset.bottom) / 2;

        wtl::ChildLayout layout(dialog);
        Place(layout, IDC_ENABLE, enable.left, comboLeft - gap - enable.left);
        Place(layout, IDC_EQ_PRESET, comboLeft, comboWidth, shift);
        Place(layout, IDC_EQ_RESET, right - resetWidth, resetWidth);
        Place(layout, IDC_GAIN_UNITS, right + gap, units.right - right - gap);
        layout.Apply();
    }
}
