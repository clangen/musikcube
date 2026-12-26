#pragma once
#include <windows.h>

namespace wtl {
    // Reserve the selection stripe on every row so the icon, label and inline
    // editor remain aligned as selection changes.
    struct SidebarMetrics {
        explicit SidebarMetrics(int size, bool nested = false)
        : iconSize(size)
        , stripe(MulDiv(size, StripeWidth, IconWidth))
        , indent(nested ? MulDiv(size, ChildIndent, IconWidth) : 0)
        , iconLeft(indent + stripe + size / 4)
        , textLeft(iconLeft + size + MulDiv(size, 6, IconWidth)) {}

        int iconSize, stripe, indent, iconLeft, textLeft;

    private:
        static constexpr int StripeWidth = 8;
        static constexpr int ChildIndent = 12;
        static constexpr int IconWidth = 16;
    };

    // An expanded source keeps its chevron when the action button fades in.
    enum class SidebarChevron { None, Collapsed, Expanded };
    enum class SidebarAction { None, Add, AddOnHover, Clear };
    struct SidebarActions {
        SidebarChevron chevron = SidebarChevron::None;
        SidebarAction action = SidebarAction::None;

        bool Empty() const { return chevron == SidebarChevron::None && action == SidebarAction::None; }
    };
    enum class SidebarContent { Label, PlaylistEditor, SearchEditor, AcceptedSearch };
    enum class SidebarButtonState { None, ChevronHover, ActionHover, ActionPressed };

    // Use the same button bounds for drawing, hit testing and popup placement.
    struct SidebarButtons {
        SidebarButtons() = default;
        SidebarButtons(HWND list, RECT row, int iconSize, SidebarActions actions);

        RECT action {}, chevron {};
        int textRight = 0;
    };

    // Adds buffered drawing and animated selection to a fixed-height sidebar.
    bool AttachSidebar(HWND list);

    // Bracket one update to a visible sidebar. Supply the index of the first
    // child and child count in each layout. Use zero count for an absent group.
    // Call Begin before removing any rows, then Animate after enabling redraw.
    void BeginSidebarRows(HWND list, int oldFirst, int oldCount, int newFirst, int newCount);
    void AnimateSidebarRows(HWND list);

    bool DrawSidebarItem(const DRAWITEMSTRUCT& item, bool heading, HFONT bold, HICON icon,
        const SidebarMetrics& metrics, bool dropTarget, bool hovered, SidebarActions actions, SidebarButtonState state,
        SidebarContent content = SidebarContent::Label);
}
