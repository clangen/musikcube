#pragma once

#include <windows.h>

namespace wtl {
    // Own a compatible bitmap and its DC together. A caller can copy several
    // different views of the same drawing before releasing it.
    class PaintBuffer {
    public:
        PaintBuffer() = default;
        PaintBuffer(const PaintBuffer&) = delete;
        PaintBuffer& operator=(const PaintBuffer&) = delete;
        ~PaintBuffer() { Reset(); }

        void Reset() {
            if (memory) {
                SelectObject(memory, previous);
                DeleteObject(bitmap);
                DeleteDC(memory);
                memory = nullptr;
            }
        }

        template<typename Painter> bool Capture(HDC target, const RECT bounds, Painter&& paint) {
            Reset();
            const int width = bounds.right - bounds.left;
            const int height = bounds.bottom - bounds.top;
            if (!target || width <= 0 || height <= 0) {
                return false;
            }

            memory = CreateCompatibleDC(target);
            if (!memory) {
                return false;
            }

            bitmap = CreateCompatibleBitmap(target, width, height);
            previous = bitmap ? SelectObject(memory, bitmap) : nullptr;
            if (!previous || previous == HGDI_ERROR) {
                if (bitmap) {
                    DeleteObject(bitmap);
                }
                DeleteDC(memory);
                memory = nullptr;
                return false;
            }

            // Logical coordinates may start outside the visible window.
            // Restore the mapping and release any borrowed fonts after painting.
            SetViewportOrgEx(memory, -bounds.left, -bounds.top, nullptr);
            const int saved = SaveDC(memory);
            if (!saved) {
                Reset();
                return false;
            }
            paint(memory);
            RestoreDC(memory, saved);
            return true;
        }

        bool CopyTo(HDC target, const RECT& view, int shift = 0, int shiftY = 0) const {
            return memory && target &&
                BitBlt(target, view.left, view.top, view.right - view.left, view.bottom - view.top, memory,
                    view.left - shift, view.top - shiftY, SRCCOPY);
        }

        bool StretchTo(HDC target, const RECT& from, const RECT& to) const {
            return this->memory && target &&
                StretchBlt(target, to.left, to.top, to.right - to.left, to.bottom - to.top, this->memory, from.left,
                    from.top, from.right - from.left, from.bottom - from.top, SRCCOPY);
        }

    private:
        HDC memory = nullptr;
        HBITMAP bitmap = nullptr;
        HGDIOBJ previous = nullptr;
    };

    // Paint in the caller's coordinates, then copy through the target DC's existing clip.
    // Snapshot the bounds in case the painter adjusts its layout rectangle.
    // If a buffer cannot be created or copied, the same painter is run directly.
    template<typename Painter> void PaintBuffered(HDC target, const RECT bounds, Painter&& paint) {
        if (!target || IsRectEmpty(&bounds)) {
            return;
        }

        PaintBuffer buffer;
        if (!buffer.Capture(target, bounds, paint) || !buffer.CopyTo(target, bounds)) {
            int saved = SaveDC(target);
            paint(target);

            if (saved) {
                RestoreDC(target, saved);
            }
        }
    }
}
