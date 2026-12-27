#pragma once

#include <windows.h>
#include <uxtheme.h>
#include <optional>
#include <vector>

namespace wtl {
    class Frame;
    class PaintBuffer;

    /* invisible controls keep their assigned size. gone controls occupy no space. */
    enum class Visibility { Visible, Invisible, Gone };

    /* queue sibling positions with `Place()` and call `Apply()` once.
    a child can lay out its own controls from WM_SIZE during the batch. */
    class ChildLayout {
    public:
        explicit ChildLayout(HWND parent)
        : parent(parent) {}

        HWND Parent() const { return this->parent; }

        /* omit visibility or the insertion point to preserve that attribute.
        an explicit HWND_TOP is meaningful even though its value is zero. */
        void Place(HWND child, int x, int y, int width, int height, std::optional<Visibility> visibility = {},
            std::optional<HWND> after = {});

        /* hide a child omitted from this layout without resizing its native
        window. a list can then reuse its columns when it returns. */
        void Hide(HWND child);

        // An attached Frame supplies a single preview for the entire drag.
        bool Resizing() const;

        // Preserve the pixels behind layered controls before reparenting them.
        static void Snapshot(HWND parent, RECT screenBounds);
        void Apply();

    private:
        friend class Frame;
        // Prepare the current frame before Windows resizes its backing surface.
        static bool BeginPreview(HWND parent, RECT& bounds, PaintBuffer* capture = nullptr);

        // Call on release or lost capture so controls can resume native painting.
        static void FinishPreview(HWND parent, RECT& bounds);

        struct Placement {
            HWND child;
            HWND after;
            int x, y;
            int width, height;
            UINT flags;
            bool pauseRedraw;
        };

        void SetRedraw(BOOL enabled);
        void MoveChildren();
        bool PaintPreview(PaintBuffer* capture = nullptr, const Frame* cached = nullptr);
        bool DrawChildren(HDC dc, HPAINTBUFFER buffer, const Frame* cached) const;

        HWND parent;
        RECT dirty {};
        std::vector<Placement> placements;
    };
}
