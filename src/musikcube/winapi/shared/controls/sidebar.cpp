#include "sidebar.h"
#include "list-box.h"
#include "animation/animation.h"
#include "theme/theme.h"
#include "icon-button.h"
#include "drawing/panel.h"
#include "drawing/rounded.h"
#include "drawing/control-style.h"
#include <algorithm>
#include <commctrl.h>
#include <map>
#include <memory>
#include <string>

namespace wtl {
    namespace {
        enum class Glyph { Right, Down, Plus, Clear };

        void DrawGlyph(HDC dc, RECT glyph, Glyph shape, double hover, double opacity) {
            const float scale = (glyph.right - glyph.left) / float(IconButton::RoundSize);
            const float x = (glyph.left + glyph.right) * 0.5f;
            const float y = (glyph.top + glyph.bottom) * 0.5f;
            const float half = 3.25f * scale;
            const float offset = half / 2;
            const auto alpha = static_cast<BYTE>((150 + 70 * hover) * opacity + 0.5);
            Gdiplus::Graphics graphics(dc);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            Gdiplus::Pen pen(Tint(Theme::Current().foreground, alpha), 2.0f * scale);
            pen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            if (shape == Glyph::Plus || shape == Glyph::Clear) {
                // Stroke both arms together so their translucent center stays even.
                Gdiplus::GraphicsPath path;
                const float dx = shape == Glyph::Plus ? half : half * 0.7071f;
                const float dy = shape == Glyph::Plus ? 0 : dx;
                path.AddLine(x - dx, y - dy, x + dx, y + dy);
                path.StartFigure();
                path.AddLine(x + dy, y - dx, x - dy, y + dx);
                graphics.DrawPath(&pen, &path);
            }
            else if (shape == Glyph::Down) {
                const Gdiplus::PointF points[] { { x - half, y - offset }, { x, y + offset },
                    { x + half, y - offset } };
                graphics.DrawLines(&pen, points, 3);
            }
            else {
                const Gdiplus::PointF points[] { { x - offset, y - half }, { x + offset, y },
                    { x - offset, y + half } };
                graphics.DrawLines(&pen, points, 3);
            }
        }

        // The list already contains the final rows. Only the removed children
        // need a snapshot. Draw every other row live so selection and hover
        // can change while the branches are opening and closing.
        struct Branches {
            Animation motion;
            PaintBuffer removed;
            RECT bounds {};
            int top = 0, height = 0;
            int oldFirst = 0, oldHeight = 0, oldWidth = 0;
            int newFirst = 0, newCount = 0;
            double progress = 1;
            bool deferredHover = false;

            void Stop(HWND list) {
                motion.Stop();
                removed.Reset();
                height = 0;
                deferredHover = false;
                InvalidateRect(list, nullptr, FALSE);
            }

            void Begin(HWND list, int first, int count, int next, int added) {
                Stop(list);
                GetClientRect(list, &bounds);
                top = static_cast<int>(SendMessageW(list, LB_GETTOPINDEX, 0, 0));
                const int size = static_cast<int>(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0));
                if (size <= 0 || IsRectEmpty(&bounds) || (count && first < top) || (added && next < top)) {
                    return;
                }

                // Limit the travel to one viewport even for thousands of children.
                oldFirst = first;
                newFirst = next;
                newCount = added;
                oldHeight = 0;
                const int last = top + (bounds.bottom - 1) / size;
                if (count > 0 && first <= last) {
                    RECT area = bounds;
                    area.top = (first - top) * size;
                    oldHeight = static_cast<int>(std::min<long long>(bounds.bottom - area.top, 1LL * count * size));
                    area.bottom = area.top + oldHeight;
                    // The screen may still show an interrupted opening animation.
                    // Ask the list to paint its actual rows into the snapshot.
                    oldWidth = area.right;
                    HDC dc = GetDC(list);
                    const bool copied = removed.Capture(dc, area, [&](HDC copy) {
                        SendMessageW(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(copy), PRF_CLIENT);
                    });
                    ReleaseDC(list, dc);
                    if (!copied) {
                        return;
                    }
                }
                if (oldHeight || (added > 0 && next <= last)) {
                    height = size;
                }
            }

            void Start(HWND list) {
                RECT current {};
                GetClientRect(list, &current);
                if (!height || IsRectEmpty(&current) || current.bottom != bounds.bottom ||
                    SendMessageW(list, LB_GETTOPINDEX, 0, 0) != top ||
                    SendMessageW(list, LB_GETITEMHEIGHT, 0, 0) != height)
                {
                    Stop(list);
                    return;
                }
                // Adding rows can show a scrollbar without moving the rows vertically.
                bounds = current;
                motion.Start(
                    list, 135, Easing::Smooth,
                    [this, list](double t) {
                        progress = t;
                        if (t == 1) {
                            const bool hover = deferredHover;
                            Stop(list);
                            POINT cursor {};
                            if (hover && GetCursorPos(&cursor) && WindowFromPoint(cursor) == list) {
                                ScreenToClient(list, &cursor);
                                PostMessageW(list, WM_MOUSEMOVE, 0, MAKELPARAM(cursor.x, cursor.y));
                            }
                        }
                        else {
                            InvalidateRect(list, nullptr, FALSE);
                        }
                    },
                    20);
            }

            void Paint(HWND list, HDC dc) const {
                const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
                const int selected = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
                const UINT id = GetDlgCtrlID(list);
                int y = 0;
                const auto draw = [&](int index) {
                    DRAWITEMSTRUCT item { ODT_LISTBOX, id, static_cast<UINT>(index), ODA_DRAWENTIRE,
                        index == selected ? ODS_SELECTED : 0u, list, dc, { 0, y, bounds.right, y + height },
                        static_cast<ULONG_PTR>(SendMessageW(list, LB_GETITEMDATA, index, 0)) };
                    SendMessageW(GetParent(list), WM_DRAWITEM, id, reinterpret_cast<LPARAM>(&item));
                    y += height;
                };

                // The closing branch's insertion point shifts when a branch
                // above it opens. Clip the two blocks without stretching text.
                const int closing = oldFirst + (newFirst < oldFirst ? newCount : 0);
                for (int row = top; row <= count && y < bounds.bottom;) {
                    if (row == closing && oldHeight) {
                        const int visible = static_cast<int>(oldHeight * (1 - progress) + 0.5);
                        removed.CopyTo(dc, { 0, y, std::min<int>(oldWidth, bounds.right), y + visible }, 0,
                            y - (oldFirst - top) * height);
                        y += visible;
                    }
                    if (row == count) {
                        break;
                    }
                    if (row == newFirst && newCount) {
                        const auto space = std::min<long long>(bounds.bottom, 1LL * newCount * height);
                        const int bottom = y + static_cast<int>(space * progress + 0.5);
                        const int saved = SaveDC(dc);
                        IntersectClipRect(dc, 0, y, bounds.right, bottom);
                        const int end = std::min(count, row + newCount);
                        while (y < bottom && row < end) {
                            draw(row++);
                        }
                        RestoreDC(dc, saved);
                        row = end;
                        y = bottom;
                    }
                    else {
                        draw(row++);
                    }
                }
            }
        };

        struct HoverOpacity {
            double row = 0, action = 0, chevron = 0;
        };

        // Each row fades independently. Crossing into a new row or reversing
        // direction starts from the amounts already visible on screen.
        struct HoverFade {
            Animation animation;
            HoverOpacity current, target;

            void Update(HWND list, int row, HoverOpacity next) {
                if (target.row == next.row && target.action == next.action && target.chevron == next.chevron) {
                    return;
                }
                target = next;
                animation.Start(
                    list, 110, Easing::Smooth,
                    [this, list, row, from = current](double t) {
                        current.row = from.row + (target.row - from.row) * t;
                        current.action = from.action + (target.action - from.action) * t;
                        current.chevron = from.chevron + (target.chevron - from.chevron) * t;
                        RECT bounds {};
                        if (t > 0 &&
                            SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&bounds)) != LB_ERR) {
                            InvalidateRect(list, &bounds, FALSE);
                        }
                    },
                    20);
            }
        };

        struct SidebarState {
            Branches branches;
            Animation fade;
            RECT destination {}, dirty {};
            int selected = LB_ERR;
            int topIndex = 0;
            double progress = 1;
            std::map<int, double> outgoing;
            int opening = LB_ERR;
            std::map<int, HoverFade> hoverFades;

            HoverOpacity Hover(HWND list, int row, HoverOpacity next) {
                auto it = hoverFades.find(row);
                if (it == hoverFades.end()) {
                    if (!next.row) {
                        return {};
                    }
                    it = hoverFades.try_emplace(row).first;
                }
                auto& fade = it->second;
                fade.Update(list, row, next);
                if (!next.row && !fade.animation.Running()) {
                    hoverFades.erase(it);
                    return {};
                }
                return fade.current;
            }

            // A source below a closing branch moves to a different native
            // index. Its selection and chevron must follow the source.
            void Remap(int first, int removed, int next, int added) {
                const auto index = [=](int row) -> int {
                    if (removed && row >= first) {
                        if (row - first < removed) {
                            return LB_ERR;
                        }
                        row -= removed;
                    }
                    return added && row >= next ? row + added : row;
                };
                const int current = index(selected);
                if (current != LB_ERR) {
                    OffsetRect(&destination, 0, (current - selected) * (destination.bottom - destination.top));
                }
                selected = current;
                dirty = branches.bounds;
                std::map<int, double> fading;
                for (const auto& [row, opacity] : outgoing) {
                    if (const int mapped = index(row); mapped != LB_ERR) {
                        fading.emplace(mapped, opacity);
                    }
                }
                outgoing.swap(fading);
                // Only the parent of the inserted rows changes from right
                // to down. Selecting a parent by itself leaves its arrow alone.
                opening = added ? next - 1 : LB_ERR;

                // Keep a hover fade only if its row stayed in place.
                for (auto it = hoverFades.begin(); it != hoverFades.end();) {
                    if (index(it->first) != it->first) {
                        it = hoverFades.erase(it);
                    }
                    else {
                        ++it;
                    }
                }
            }

            double Opacity(int row) const {
                const auto previous = outgoing.find(row);
                const double from = previous == outgoing.end() ? 0 : previous->second;
                return from * (1 - progress) + (row == selected ? progress : 0);
            }

            // Observe the final selection once per paint. A single click can
            // cause several list updates before the owner finishes navigation.
            void UpdateSelection(HWND list) {
                const int row = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
                const int top = static_cast<int>(SendMessageW(list, LB_GETTOPINDEX, 0, 0));
                RECT target {};
                if (!HasBackdrop(list) || row == LB_ERR ||
                    SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&target)) == LB_ERR)
                {
                    ResetSelection(list);
                    return;
                }

                // Scrolling and scaling move the rows themselves. Keep the highlight attached.
                const bool sameLayout =
                    topIndex == top && destination.bottom - destination.top == target.bottom - target.top;
                if (sameLayout && row == selected) {
                    destination = target;
                    return;
                }
                topIndex = top;
                if (!sameLayout || selected == LB_ERR) {
                    ResetSelection(list);
                    selected = row;
                    destination = target;
                    return;
                }

                // On rapid clicks, fade from the mix already on screen. Usually
                // only the last selected row contributes to the outgoing fill.
                if (!fade.Running()) {
                    outgoing.clear();
                    dirty = destination;
                }
                for (auto& [index, opacity] : outgoing) {
                    opacity *= 1 - progress;
                }
                outgoing[selected] += progress;
                UnionRect(&dirty, &dirty, &target);
                selected = row;
                destination = target;
                if (opening != row) {
                    opening = LB_ERR;
                }

                const auto update = [this, list](double t) {
                    progress = t;
                    InvalidateRect(list, &dirty, FALSE);
                    // Start can run inside WM_PAINT. Only flush live timer ticks.
                    if (t > 0 && fade.Running()) {
                        UpdateWindow(list);
                    }
                };
                constexpr UINT maxStepMs = 18;
                fade.Start(list, 220, Easing::Smooth, update, maxStepMs);
            }

            void ResetSelection(HWND list) {
                if (fade.Running()) {
                    fade.Stop();
                    InvalidateRect(list, &dirty, FALSE);
                }
                selected = LB_ERR;
                opening = LB_ERR;
                outgoing.clear();
                progress = 1;
            }
        };

        LRESULT CALLBACK SidebarInput(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
            auto* sidebar = reinterpret_cast<SidebarState*>(data);
            auto& branches = sidebar->branches;
            // The owner hit-tests against the final row positions. A small
            // movement before button-up is still hover unless the list has
            // captured the pointer for a drag.
            if (message == WM_MOUSELEAVE) {
                branches.deferredHover = false;
            }
            if (branches.motion.Running() && message == WM_MOUSEMOVE && GetCapture() != list) {
                branches.deferredHover = true;
                return 0;
            }
            if (branches.motion.Running() &&
                (message == WM_SIZE || message == WM_VSCROLL || message == WM_MOUSEWHEEL || message == WM_KEYDOWN ||
                    message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == LB_ITEMFROMPOINT ||
                    message == LB_SETTOPINDEX || message == LB_SETITEMHEIGHT || message == LB_INSERTSTRING ||
                    message == LB_DELETESTRING || message == LB_ADDSTRING || message == LB_RESETCONTENT ||
                    message == WM_SHOWWINDOW))
            {
                branches.Stop(list);
            }
            if (message == WM_VSCROLL || message == WM_MOUSEWHEEL ||
                (message == LB_SETTOPINDEX && w != static_cast<WPARAM>(SendMessageW(list, LB_GETTOPINDEX, 0, 0))))
            {
                sidebar->hoverFades.clear();
            }
            if (message == WM_PAINT || message == WM_PRINTCLIENT) {
                sidebar->UpdateSelection(list);
                if (branches.motion.Running()) {
                    return ListBox::Paint(list, message, w, [&](HDC dc) {
                        branches.Paint(list, dc);
                    });
                }
            }
            else if (message == LB_RESETCONTENT || (message == WM_SHOWWINDOW && !w)) {
                sidebar->hoverFades.clear();
                sidebar->ResetSelection(list);
            }
            else if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(list, SidebarInput, id);
                delete sidebar;
            }
            return DefSubclassProc(list, message, w, l);
        }
    }

    void BeginSidebarRows(HWND list, int oldFirst, int oldCount, int newFirst, int newCount) {
        DWORD_PTR data = 0;
        if (oldCount < 0 || newCount < 0 || (oldCount && oldFirst < 0) || (newCount && newFirst < 0)) {
            return;
        }
        if (GetWindowSubclass(list, SidebarInput, 1, &data)) {
            auto& sidebar = *reinterpret_cast<SidebarState*>(data);
            sidebar.branches.Begin(list, oldFirst, oldCount, newFirst, newCount);
            sidebar.Remap(oldFirst, oldCount, newFirst, newCount);
        }
    }

    void AnimateSidebarRows(HWND list) {
        DWORD_PTR data = 0;
        if (GetWindowSubclass(list, SidebarInput, 1, &data)) {
            reinterpret_cast<SidebarState*>(data)->branches.Start(list);
        }
    }

    bool AttachSidebar(HWND list) {
        constexpr auto required = LBS_OWNERDRAWFIXED | LBS_HASSTRINGS;
        if ((GetWindowLongPtrW(list, GWL_STYLE) & required) != required) {
            return false;
        }
        DWORD_PTR existing = 0;
        if (GetWindowSubclass(list, SidebarInput, 1, &existing) || !ListBox::Attach(list)) {
            return false;
        }
        auto sidebar = std::make_unique<SidebarState>();
        if (!SetWindowSubclass(list, SidebarInput, 1, reinterpret_cast<DWORD_PTR>(sidebar.get()))) {
            return false;
        }
        sidebar.release();
        return true;
    }

    SidebarButtons::SidebarButtons(HWND list, RECT row, int iconSize, SidebarActions actions) {
        // Center the rightmost icon where it sits on single-button rows.
        // Reserve the second slot even at rest so hovering never moves text.
        const int inset = ControlStyle::For(list).SidebarInset(iconSize);
        const int spacing = MulDiv(iconSize, 22, 16);
        const int center = row.right - inset - iconSize;
        const int left = center - spacing / 2;
        const RECT slot { left, row.top, left + spacing, row.bottom };
        textRight = center - iconSize;
        if (actions.chevron != SidebarChevron::None) {
            chevron = slot;
        }
        if (actions.action != SidebarAction::None) {
            action = slot;
            if (actions.chevron != SidebarChevron::None) {
                OffsetRect(&action, -spacing, 0);
                textRight -= spacing;
            }
        }
    }

    bool DrawSidebarItem(const DRAWITEMSTRUCT& item, bool heading, HFONT bold, HICON icon,
        const SidebarMetrics& metrics, bool dropTarget, bool hovered, SidebarActions actions, SidebarButtonState state,
        SidebarContent content) {
        if (item.itemID == UINT(-1) || IsRectEmpty(&item.rcItem)) {
            return true;
        }

        const int iconSize = metrics.iconSize;
        const bool selected = !heading && (item.itemState & ODS_SELECTED);
        const bool focused = (item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT);
        const int saved = SaveDC(item.hDC);
        RECT rect = item.rcItem;
        HBRUSH brush = (HBRUSH) GetStockObject(DC_BRUSH);
        ControlStyle::SidebarLayout layout {};
        double expansion = actions.chevron == SidebarChevron::Expanded ? 1 : 0;
        using State = SidebarButtonState;
        const bool overAction = state == State::ActionHover || state == State::ActionPressed;
        HoverOpacity hover { hovered || state != State::None ? 1.0 : 0.0, overAction ? 1.0 : 0.0,
            state == State::ChevronHover ? 1.0 : 0.0 };
        if (dropTarget) {
            const auto& colors = Theme::Current();
            layout.textColor = colors.foreground;
            SetDCBrushColor(item.hDC, colors.dropTarget);
            FillRect(item.hDC, &rect, brush);
            SetDCBrushColor(item.hDC, colors.dropBorder);
            FrameRect(item.hDC, &rect, brush);
        }
        else {
            ControlStyle::SidebarRow row { metrics, heading, selected, hover.row, focused };
            row.content = content;
            DWORD_PTR data = 0;
            if (GetWindowSubclass(item.hwndItem, SidebarInput, 1, &data)) {
                auto& sidebar = *reinterpret_cast<SidebarState*>(data);
                const int index = static_cast<int>(item.itemID);
                hover = sidebar.Hover(item.hwndItem, index, hover);
                row.hoverOpacity = hover.row;
                if (sidebar.fade.Running()) {
                    row.selectionOpacity = sidebar.Opacity(index);
                    if (index == sidebar.opening && selected) {
                        expansion *= row.selectionOpacity;
                    }
                }
            }
            layout = ControlStyle::For(item.hwndItem).DrawRow(item.hwndItem, item.hDC, rect, row);
        }

        if (heading) {
            rect.left += layout.headingLeft;
        }
        else {
            if (icon) {
                DrawIconEx(item.hDC, rect.left + metrics.iconLeft, (rect.top + rect.bottom - iconSize) / 2, icon,
                    iconSize, iconSize, 0, nullptr, DI_NORMAL);
            }

            rect.left += metrics.textLeft;
        }

        if (!actions.Empty()) {
            const SidebarButtons buttons(item.hwndItem, item.rcItem, iconSize, actions);
            const auto drawCircle = [&](RECT slot, double hot, double visible, bool pressed = false) {
                const int side = std::min<int>(slot.bottom - slot.top, MulDiv(iconSize, IconButton::RoundSize, 16));
                const int left = (slot.left + slot.right - side) / 2;
                const int top = (slot.top + slot.bottom - side) / 2;
                const RECT bounds { left, top, left + side, top + side };
                // Both controls use the same tint. The plus fades with the row.
                const double opacity = pressed ? 0.23 : 0.055 * visible + 0.095 * hot;
                IconButton::DrawCircle(
                    item.hDC, bounds, Theme::Current().foreground, layout.buttonBackground, false, opacity);
                return bounds;
            };

            if (!IsRectEmpty(&buttons.chevron)) {
                const auto bounds = drawCircle(buttons.chevron, hover.chevron, 1.0);
                if (expansion < 1) {
                    DrawGlyph(item.hDC, bounds, Glyph::Right, hover.row, 1 - expansion);
                }
                if (expansion > 0) {
                    DrawGlyph(item.hDC, bounds, Glyph::Down, hover.row, expansion);
                }
            }

            const double visible = actions.action == SidebarAction::AddOnHover ? hover.row : 1.0;
            if (!IsRectEmpty(&buttons.action) && visible > 0) {
                const auto bounds = drawCircle(buttons.action, hover.action, visible, state == State::ActionPressed);
                const auto glyph = actions.action == SidebarAction::Clear ? Glyph::Clear : Glyph::Plus;
                DrawGlyph(item.hDC, bounds, glyph, hover.row, visible);
            }
            rect.right = buttons.textRight;
        }

        const auto length = SendMessageW(item.hwndItem, LB_GETTEXTLEN, item.itemID, 0);

        if (length >= 0 && (content == SidebarContent::Label || content == SidebarContent::AcceptedSearch)) {
            std::wstring text(size_t(length) + 1, L'\0');
            SendMessageW(item.hwndItem, LB_GETTEXT, item.itemID, (LPARAM) text.data());
            SelectObject(item.hDC, heading || selected ? bold : (HFONT) SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
            SetBkMode(item.hDC, TRANSPARENT);
            SetTextColor(item.hDC, layout.textColor);
            constexpr UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
            if (!dropTarget) {
                DrawPanelText(item.hwndItem, item.hDC, text.c_str(), -1, rect, format);
            }
            else {
                DrawTextW(item.hDC, text.c_str(), -1, &rect, format);
            }
        }

        RestoreDC(item.hDC, saved);

        return true;
    }
}
