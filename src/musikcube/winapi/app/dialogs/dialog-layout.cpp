#include "dialog-layout.h"
#include "resources/resources.h"
#include "shared/layout/child-layout.h"
#include "shared/layout/measure.h"
#include <algorithm>
#include <initializer_list>
#include <utility>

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

        /* measure changes from the resource so we keep the original gaps,
        tab order and alignment when a translation needs more room. */
        void Expand(wtl::ChildLayout& layout, int id, int shift, int extra = 0) {
            const auto box = Bounds(layout.Parent(), id);
            Place(layout, id, box.left + shift, box.right - box.left + extra);
        }

        int LabelExtra(HWND dialog, std::initializer_list<int> labels) {
            int extra = 0;
            for (int id : labels) {
                extra = std::max(extra, wtl::CaptionWidth(GetDlgItem(dialog, id)) - Width(dialog, id));
            }
            return extra;
        }

        int ComboExtra(HWND dialog, int id) {
            return std::max(0, wtl::FitComboDropDown(GetDlgItem(dialog, id)) - Width(dialog, id));
        }

        int ButtonExtra(HWND dialog, int id) {
            return Button(dialog, id) - Width(dialog, id);
        }

        int CheckExtra(HWND dialog, std::initializer_list<int> checks) {
            int extra = 0;
            for (int id : checks) {
                extra = std::max(extra, ButtonExtra(dialog, id));
            }
            return extra;
        }

        /* work back from the right margin, preserving the template's
        spacing between adjacent buttons. */
        int Footer(wtl::ChildLayout& layout, int extra, std::initializer_list<int> fromRight) {
            for (int id : fromRight) {
                const int growth = ButtonExtra(layout.Parent(), id);
                extra -= growth;
                Expand(layout, id, extra, growth);
            }
            return extra;
        }

        void Form(HWND dialog, std::initializer_list<std::pair<int, int>> fields, std::initializer_list<int> checks,
            std::initializer_list<int> footer, int inputExtra = 0) {
            int label = 0;
            for (auto [caption, input] : fields) {
                label = std::max(label, LabelExtra(dialog, { caption }));
            }
            int buttons = 0;
            for (int id : footer) {
                buttons += ButtonExtra(dialog, id);
            }
            const int extra = std::max({ label + inputExtra, CheckExtra(dialog, checks), buttons });
            if (!extra) {
                return;
            }

            Grow(dialog, extra);
            wtl::ChildLayout layout(dialog);
            for (auto [caption, input] : fields) {
                Expand(layout, caption, 0, label);
                Expand(layout, input, label, extra - label);
            }
            for (int id : checks) {
                Expand(layout, id, 0, extra);
            }
            Footer(layout, extra, footer);
            layout.Apply();
        }
    }

    void Appearance(HWND dialog) {
        Form(dialog, { { IDC_THEME_LABEL, IDC_THEME } },
            { IDC_ACRYLIC, IDC_CLOSE_TO_TRAY, IDC_FLIP_TRANSPORT, IDC_METER_COLORS }, { IDOK },
            ComboExtra(dialog, IDC_THEME));
    }

    void Name(HWND dialog) {
        Form(dialog, { { IDC_NAME_LABEL, IDC_NAME } }, {}, { IDCANCEL, IDOK });
    }

    void ServerSettings(HWND dialog) {
        Form(dialog,
            { { IDC_METADATA_PORT_LABEL, IDC_METADATA_PORT }, { IDC_AUDIO_PORT_LABEL, IDC_AUDIO_PORT },
                { IDC_PASSWORD_LABEL, IDC_SERVER_PASSWORD }, { IDC_CACHE_LABEL, IDC_CACHE_COUNT },
                { IDC_TRANSCODE_LABEL, IDC_TRANSCODE_LIMIT } },
            { IDC_ALLOW_INCOMING, IDC_USE_IPV6, IDC_WAIT_FOR_TRANSCODING }, { IDOK, IDCANCEL });
    }

    void Connections(HWND dialog) {
        const int add = ButtonExtra(dialog, IDC_LIBRARY_NEW);
        const int remove = ButtonExtra(dialog, IDC_LIBRARY_REMOVE);
        const int list = std::max(add + remove, LabelExtra(dialog, { IDC_LIBRARY_LIST_LABEL }));
        const std::initializer_list<int> labels { IDC_NAME_LABEL, IDC_HOST_LABEL, IDC_PASSWORD_LABEL,
            IDC_METADATA_PORT_LABEL, IDC_STREAMING_LABEL, IDC_ENCODER_LABEL };
        const std::initializer_list<int> checks { IDC_SERVER_TLS, IDC_ALLOW_UNTRUSTED, IDC_SERVER_PLAYBACK };
        const int label = LabelExtra(dialog, labels);
        const int audio = LabelExtra(dialog, { IDC_AUDIO_PORT_LABEL });
        const int encoder = ComboExtra(dialog, IDC_STREAMING_ENCODER);
        const int choices = encoder + ComboExtra(dialog, IDC_STREAMING_BITRATE);
        const int input =
            std::max({ audio, choices, ComboExtra(dialog, IDC_STREAMING_MODE), CheckExtra(dialog, checks) });
        const int buttons = ButtonExtra(dialog, IDOK) + ButtonExtra(dialog, IDCANCEL);
        const int extra = list + std::max(label + input, buttons);
        if (!extra) {
            return;
        }

        Grow(dialog, extra);
        wtl::ChildLayout layout(dialog);
        Expand(layout, IDC_LIBRARY_LIST_LABEL, 0, list);
        Expand(layout, IDC_LIBRARY_LIST, 0, list);
        Expand(layout, IDC_LIBRARY_NEW, 0, add);
        Expand(layout, IDC_LIBRARY_REMOVE, add, list - add);
        for (int id : labels) {
            Expand(layout, id, list, label);
        }

        const int shift = list + label;
        const int field = extra - shift;
        for (int id : { IDC_SERVER_NAME, IDC_SERVER_HOST, IDC_SERVER_PASSWORD, IDC_STREAMING_MODE }) {
            Expand(layout, id, shift, field);
        }
        for (int id : checks) {
            Expand(layout, id, shift, field);
        }
        Expand(layout, IDC_METADATA_PORT, shift, field - audio);
        Expand(layout, IDC_AUDIO_PORT_LABEL, extra - audio, audio);
        Expand(layout, IDC_AUDIO_PORT, extra);
        Expand(layout, IDC_STREAMING_ENCODER, shift, encoder);
        Expand(layout, IDC_STREAMING_BITRATE, shift + encoder, field - encoder);
        const int end = Footer(layout, extra, { IDOK, IDCANCEL });
        Expand(layout, IDC_SERVER_MESSAGE, list, end - list);
        layout.Apply();
    }

    void SmartPlaylist(HWND dialog, const std::wstring& refresh) {
        const int label = LabelExtra(dialog, { IDC_NAME_LABEL, IDC_ORDER_LABEL });
        const int owner = std::max(LabelExtra(dialog, { IDC_OWNER_LABEL }), ButtonExtra(dialog, IDC_LIMIT));
        const int tracks = LabelExtra(dialog, { IDC_TRACKS_LABEL });
        const auto reload = GetDlgItem(dialog, IDC_RELOAD);
        const int alternate = wtl::ButtonWidth(reload, refresh) - Width(dialog, IDC_RELOAD);
        const int action = std::max(ButtonExtra(dialog, IDC_RELOAD), alternate);
        const int buttons = action + ButtonExtra(dialog, IDOK) + ButtonExtra(dialog, IDCANCEL);
        const int extra = std::max(label + owner + tracks, buttons);
        if (!extra) {
            return;
        }

        Grow(dialog, extra);
        wtl::ChildLayout layout(dialog);
        for (int id : { IDC_NAME_LABEL, IDC_ORDER_LABEL }) {
            Expand(layout, id, 0, label);
        }
        for (int id : { IDC_NAME, IDC_ORDER }) {
            Expand(layout, id, label, extra - label - owner - tracks);
        }
        for (int id : { IDC_OWNER_LABEL, IDC_LIMIT }) {
            Expand(layout, id, extra - owner - tracks, owner);
        }
        Expand(layout, IDC_OWNER, extra - tracks, tracks);
        Expand(layout, IDC_MAX_TRACKS, extra - tracks);
        Expand(layout, IDC_TRACKS_LABEL, extra - tracks, tracks);
        Expand(layout, IDC_RULES, 0, extra);
        Expand(layout, IDC_MESSAGE, 0, extra - buttons);
        Expand(layout, IDC_RELOAD, extra - buttons, action);
        Footer(layout, extra, { IDCANCEL, IDOK });
        layout.Apply();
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

    void LocalLibraries(HWND dialog) {
        const int add = ButtonExtra(dialog, IDC_LIBRARY_NEW);
        const int open = ButtonExtra(dialog, IDC_LIBRARY_OPEN);
        const int list = std::max(
            add + open + ButtonExtra(dialog, IDC_LIBRARY_REMOVE), LabelExtra(dialog, { IDC_LIBRARY_LIST_LABEL }));
        const int name = LabelExtra(dialog, { IDC_NAME_LABEL });
        const int folders = ButtonExtra(dialog, IDC_ADD_FOLDER);
        const int right = std::max({ name, LabelExtra(dialog, { IDC_FOLDERS_LABEL }),
            CheckExtra(dialog, { IDC_SCAN_STARTUP, IDC_REMOVE_MISSING }),
            folders + ButtonExtra(dialog, IDC_REMOVE_FOLDER),
            ButtonExtra(dialog, IDOK) + ButtonExtra(dialog, IDCANCEL) });

        const int extra =
            list + right + std::max<LONG>(0, Bounds(dialog, IDC_FOLDER_LIST).right - Bounds(dialog, IDOK).right);
        Grow(dialog, extra);
        wtl::ChildLayout layout(dialog);
        Expand(layout, IDC_LIBRARY_LIST_LABEL, 0, list);
        Expand(layout, IDC_LIBRARY_LIST, 0, list);
        Expand(layout, IDC_LIBRARY_NEW, 0, add);
        Expand(layout, IDC_LIBRARY_OPEN, add, open);
        Expand(layout, IDC_LIBRARY_REMOVE, add + open, list - add - open);
        Expand(layout, IDC_NAME_LABEL, list, name);
        Expand(layout, IDC_NAME, list + name, right - name);
        const int edge = Bounds(dialog, IDOK).right + extra;
        for (int id : { IDC_FOLDERS_LABEL, IDC_FOLDER_LIST, IDC_SCAN_STARTUP, IDC_REMOVE_MISSING }) {
            const int left = Bounds(dialog, id).left + list;
            Place(layout, id, left, edge - left);
        }
        Expand(layout, IDC_ADD_FOLDER, list, folders);
        Expand(layout, IDC_REMOVE_FOLDER, list + folders, ButtonExtra(dialog, IDC_REMOVE_FOLDER));
        const int end = Footer(layout, extra, { IDOK, IDCANCEL });
        Expand(layout, IDC_MESSAGE, 0, end);
        layout.Apply();
    }

    void Uri(HWND dialog) {
        wtl::ChildLayout layout(dialog);
        const auto source = Bounds(dialog, IDC_URI_SOURCE);
        const int left = PlaceButtons(layout, { IDC_URI_PLAY, IDC_URI_PAUSE, IDC_URI_STOP });
        const wtl::TextMetrics metrics(GetDlgItem(dialog, IDC_URI_STATUS));
        int status = std::max<int>(metrics.Caption().cx, metrics.Width(UnknownState));
        for (auto state : UriStates) {
            status = std::max(status, metrics.Width(state));
        }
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

    void Message(HWND dialog, const std::wstring& text, int id) {
        const auto message = GetDlgItem(dialog, id);
        SetWindowTextW(message, text.c_str());
        const auto area = Bounds(dialog, id);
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

    void Equalizer(HWND dialog, int minimumWidth) {
        const auto enable = Bounds(dialog, IDC_ENABLE);
        const auto units = Bounds(dialog, IDC_GAIN_UNITS);
        const auto reset = Bounds(dialog, IDC_EQ_RESET);
        const auto preset = Bounds(dialog, IDC_EQ_PRESET);
        const int gap = enable.left;
        const int gain = std::max(Width(dialog, IDC_GAIN_UNITS), wtl::CaptionWidth(GetDlgItem(dialog, IDC_GAIN_UNITS)));
        const int resetWidth = Button(dialog, IDC_EQ_RESET);
        const int enableWidth = wtl::ButtonWidth(GetDlgItem(dialog, IDC_ENABLE));
        const int close = Button(dialog, IDOK);
        const int preferred = wtl::FitComboDropDown(GetDlgItem(dialog, IDC_EQ_PRESET));

        /* keep the preset list usable without stretching the dialog for a single long entry. */
        const int fixed = enableWidth + resetWidth + gain + 3 * gap;
        const int required =
            std::max({ minimumWidth, close, fixed + std::min(preferred, Width(dialog, IDC_EQ_PRESET)) });
        const int extra = std::max<int>(0, required - (units.right - enable.left));
        Grow(dialog, extra);
        const int right = units.right + extra - gain - gap;
        const int comboWidth = std::min<int>(preferred, units.right + extra - enable.left - fixed);
        const int comboLeft = right - resetWidth - gap - comboWidth;
        const int shift = (reset.top + reset.bottom - preset.top - preset.bottom) / 2;

        wtl::ChildLayout layout(dialog);
        Place(layout, IDC_ENABLE, enable.left, comboLeft - gap - enable.left);
        Place(layout, IDC_EQ_PRESET, comboLeft, comboWidth, shift);
        Place(layout, IDC_EQ_RESET, right - resetWidth, resetWidth);
        Place(layout, IDC_GAIN_UNITS, right + gap, gain);
        Place(layout, IDOK, units.right + extra - close, close);
        layout.Apply();
    }
}
