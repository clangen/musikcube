#include "child-layout.h"
#include "drawing/panel.h"
#include "drawing/frame.h"
#include "theme/theme.h"
#include <algorithm>
#include <dwmapi.h>

namespace wtl {
    namespace {
        constexpr wchar_t PreviewLayer[] = L"wtl.Frame.PreviewLayer";

        bool CopyChild(const PaintBuffer& snapshot, HDC dc, HPAINTBUFFER buffer, HWND child, RECT source, RECT target) {
            const int dx = target.left - source.left;
            const int dy = target.top - source.top;
            RECT body = source;
            OffsetRect(&body, dx, dy);
            if (EqualRect(&body, &target)) {
                return snapshot.CopyTo(dc, target, dx, dy);
            }

            /* keep the scrollbar and border at the new outer edges. text
            and rows inside the client area stay at their original scale. */
            RECT client {};
            GetClientRect(child, &client);
            MapWindowPoints(child, GetParent(child), reinterpret_cast<POINT*>(&client), 2);
            const int right = std::clamp<LONG>(source.right - client.right, 0, target.right - target.left);
            const int bottom = std::clamp<LONG>(source.bottom - client.bottom, 0, target.bottom - target.top);
            if (right &&
                !snapshot.StretchTo(dc, { source.right - right, source.top, source.right, source.bottom },
                    { target.right - right, target.top, target.right, target.bottom }))
            {
                return false;
            }
            if (bottom &&
                !snapshot.StretchTo(dc, { source.left, source.bottom - bottom, source.right, source.bottom },
                    { target.left, target.bottom - bottom, target.right, target.bottom }))
            {
                return false;
            }
            body.right -= right;
            body.bottom -= bottom;
            target.right -= right;
            target.bottom -= bottom;
            if ((right || bottom) && (target.right > body.right || target.bottom > body.bottom)) {
                FillPanel(child, dc, target, Theme::Current().surface);
                if (buffer && Frame::IsOpaqueLayer(child) && FAILED(BufferedPaintSetAlpha(buffer, &target, 255))) {
                    return false;
                }
            }
            return !IntersectRect(&body, &body, &target) || snapshot.CopyTo(dc, body, dx, dy);
        }

        void SuspendLayers(HWND parent) {
            for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                BYTE alpha = 0;
                DWORD flags = 0;
                // Hidden lists can become visible in the middle of the same batch.
                if (!Frame::IsOpaqueLayer(child) || !GetLayeredWindowAttributes(child, nullptr, &alpha, &flags) ||
                    flags != LWA_ALPHA || alpha != 255)
                {
                    continue;
                }

                // Leave the control visible for WM_PRINT, but present only its
                // pixels in the shared preview until the drag ends.
                if (SetPropW(child, PreviewLayer, parent) && !SetLayeredWindowAttributes(child, 0, 0, LWA_ALPHA)) {
                    RemovePropW(child, PreviewLayer);
                }
            }
        }

        void RestoreLayers(HWND parent) {
            bool painted = false;
            for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                if (GetPropW(child, PreviewLayer) && IsWindowVisible(child)) {
                    RedrawWindow(child, nullptr, nullptr,
                        RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
                    painted = true;
                }
            }

            // Windows can apply the opacity change before it presents the new
            // list pixels, exposing white strips where the lists moved. Keep
            // the preview up for one presentation after the whole batch paints.
            if (painted) {
                GdiFlush();
                DwmFlush();
            }

            for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                if (RemovePropW(child, PreviewLayer)) {
                    SetLayeredWindowAttributes(child, 0, 255, LWA_ALPHA);
                }
            }
        }
    }

    void ChildLayout::Place(HWND child, int x, int y, int width, int height, std::optional<Visibility> visibility,
        std::optional<HWND> after) {
        if (!child || GetParent(child) != this->parent) {
            return;
        }

        if (visibility == Visibility::Gone) {
            width = 0;
            height = 0;
        }

        RECT current {};
        GetWindowRect(child, &current);
        MapWindowPoints(nullptr, this->parent, reinterpret_cast<POINT*>(&current), 2);
        RECT next { x, y, x + width, y + height };

        /* `IsWindowVisible()` also checks ancestors, which may temporarily
        have redraw disabled during a nested layout. */
        const bool shown = (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
        const bool visible = visibility ? *visibility == Visibility::Visible : shown;

        if (visible == shown && EqualRect(&current, &next)) {
            return;
        }

        UINT flags = SWP_NOACTIVATE | SWP_NOREDRAW;

        if (!after) {
            flags |= SWP_NOZORDER;
        }

        if (visible != shown) {
            flags |= visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        }

        /* include exposed pixels at the old location as well as the destination. */
        if (shown) {
            UnionRect(&this->dirty, &this->dirty, &current);
        }

        if (visible) {
            UnionRect(&this->dirty, &this->dirty, &next);
        }

        this->placements.push_back({ child, after.value_or(nullptr), x, y, width, height, flags, shown && visible });
    }

    void ChildLayout::Hide(HWND child) {
        if (!child || GetParent(child) != this->parent || !(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) {
            return;
        }

        RECT current {};
        GetWindowRect(child, &current);
        MapWindowPoints(nullptr, this->parent, reinterpret_cast<POINT*>(&current), 2);
        UnionRect(&this->dirty, &this->dirty, &current);

        constexpr UINT flags = SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW;
        this->placements.push_back({ child, nullptr, 0, 0, 0, 0, flags, false });
    }

    void ChildLayout::Snapshot(HWND parent, RECT screenBounds) {
        if (HasBackdrop(parent) && IsWindowVisible(parent)) {
            ChildLayout snapshot(parent);
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&screenBounds), 2);
            RECT client {};
            GetClientRect(parent, &client);
            if (IntersectRect(&snapshot.dirty, &client, &screenBounds)) {
                snapshot.PaintPreview();
            }
        }
    }

    bool ChildLayout::BeginPreview(HWND parent, RECT& bounds, PaintBuffer* capture) {
        if (!IsRectEmpty(&bounds) || (!capture && !HasBackdrop(parent)) || !IsWindowVisible(parent)) {
            return false;
        }
        ChildLayout initial(parent);
        GetClientRect(parent, &initial.dirty);
        if (!IsRectEmpty(&initial.dirty) && initial.PaintPreview(capture)) {
            bounds = initial.dirty;
            SuspendLayers(parent);
            return true;
        }
        return false;
    }

    bool ChildLayout::Resizing() const {
        auto frame = Frame::Find(parent);
        return frame && frame->resizing;
    }

    void ChildLayout::Apply() {
        if (auto frame = Frame::Find(this->parent); frame && frame->snapshot) {
            /* only move controls that will repaint at their new bounds.
            the others keep their original positions as bitmap coordinates. */
            ChildLayout live(this->parent);
            for (const auto& item : this->placements) {
                if (frame->LiveDuringResize(item.child)) {
                    live.placements.push_back(item);
                }
            }
            if (!live.placements.empty()) {
                live.MoveChildren();
            }

            /* an empty batch can still return the preview to its initial size. */
            GetClientRect(this->parent, &this->dirty);
            RedrawWindow(
                this->parent, &this->dirty, nullptr, RDW_VALIDATE | RDW_NOERASE | RDW_NOFRAME | RDW_ALLCHILDREN);
            if (this->PaintPreview(nullptr, frame)) {
                UnionRect(&frame->preview, &frame->preview, &this->dirty);
                return;
            }
            Frame::EndResize(this->parent);
            return;
        }
        if (placements.empty()) {
            return;
        }

        // A drop can move several native layers at once. Keep the old frame
        // visible until they all have their new size, just as for a live drag.
        RECT* previewBounds = Frame::Preview(parent);
        RECT oneShot {};
        const auto movesOpaqueLayer = [](const Placement& item) {
            return item.pauseRedraw && Frame::IsOpaqueLayer(item.child);
        };
        if (!previewBounds && HasBackdrop(parent) &&
            std::any_of(placements.begin(), placements.end(), movesOpaqueLayer))
        {
            previewBounds = &oneShot;
        }
        const bool preview = previewBounds && IsWindowVisible(parent);
        if (preview && IsRectEmpty(previewBounds)) {
            BeginPreview(parent, *previewBounds);
        }

        // Some controls paint directly in WM_SIZE despite SWP_NOREDRAW.
        // On a solid buffered switch, restoring redraw would itself paint
        // the new list border over the outgoing view.
        const bool pause = !preview || Resizing() || HasBackdrop(parent);
        if (pause) {
            SetRedraw(FALSE);
        }
        MoveChildren();
        if (pause) {
            SetRedraw(TRUE);
        }

        RECT client {};
        GetClientRect(parent, &client);

        if (!IntersectRect(&dirty, &dirty, &client)) {
            FinishPreview(parent, oneShot);
            return;
        }

        if (preview) {
            // The native list can call UpdateWindow on its header during
            // WM_PRINT. Retire those paints before drawing the whole batch,
            // or the new header appears on top of the previous layout.
            RedrawWindow(parent, &dirty, nullptr, RDW_VALIDATE | RDW_NOERASE | RDW_NOFRAME | RDW_ALLCHILDREN);
            if (PaintPreview()) {
                UnionRect(previewBounds, previewBounds, &dirty);
                FinishPreview(parent, oneShot);
                return;
            }
            FinishPreview(parent, *previewBounds);
        }
        RedrawWindow(parent, &dirty, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }

    void ChildLayout::FinishPreview(HWND parent, RECT& bounds) {
        if (!IsRectEmpty(&bounds)) {
            /* invalidate first so the synchronous paint in `RestoreLayers()`
            also satisfies this request for each visible list. */
            RedrawWindow(parent, &bounds, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
            RestoreLayers(parent);
            SetRectEmpty(&bounds);
        }
    }

    void ChildLayout::SetRedraw(BOOL enabled) {
        // WM_SETREDRAW(TRUE) can show hidden windows. Only pause a child
        // when it stays visible on both sides of this layout change.
        for (const auto& item : placements) {
            // Hiding and showing a layered control replaces its backing surface
            // with a blank one. Leave it visible across the entire layout.
            if (item.pauseRedraw && !Frame::IsOpaqueLayer(item.child)) {
                SendMessageW(item.child, WM_SETREDRAW, enabled, 0);
            }
        }
    }

    void ChildLayout::MoveChildren() {
        HDWP batch = BeginDeferWindowPos(static_cast<int>(placements.size()));

        for (const auto& item : placements) {
            if (!batch) {
                break;
            }

            batch = DeferWindowPos(batch, item.child, item.after, item.x, item.y, item.width, item.height, item.flags);
        }

        // A failed DeferWindowPos invalidates the whole batch. Replay every
        // requested move, including the ones queued before the failure.
        if (!batch || !EndDeferWindowPos(batch)) {
            for (const auto& item : placements) {
                SetWindowPos(item.child, item.after, item.x, item.y, item.width, item.height, item.flags);
            }
        }
    }

    bool ChildLayout::PaintPreview(PaintBuffer* capture, const Frame* cached) {
        // A normal client DC clips out the children of a WS_CLIPCHILDREN host.
        // This copy must cover them, including their borders and the gaps between them.
        HDC output = GetDCEx(parent, nullptr, DCX_CACHE);

        if (!output) {
            return false;
        }

        bool complete = false;
        IntersectClipRect(output, dirty.left, dirty.top, dirty.right, dirty.bottom);

        auto draw = [&](HDC dc, HPAINTBUFFER buffer) {
            SendMessageW(parent, WM_ERASEBKGND, reinterpret_cast<WPARAM>(dc), 0);
            complete = DrawChildren(dc, buffer, cached);
            if (complete && capture) {
                complete = false;
                capture->Capture(dc, this->dirty, [&](HDC target) {
                    complete = BitBlt(target, 0, 0, this->dirty.right, this->dirty.bottom, dc, 0, 0, SRCCOPY);
                });
            }
        };

        if (HasBackdrop(parent)) {
            // A single 32-bit surface lets the native controls paint directly
            // into the frame, including their headers, borders and scrollbars.
            HDC dc = nullptr;
            BP_PAINTPARAMS params { sizeof(params), BPPF_NOCLIP };
            if (auto buffer = BeginBufferedPaint(output, &dirty, BPBF_TOPDOWNDIB, &params, &dc)) {
                draw(dc, buffer);
                complete = SUCCEEDED(EndBufferedPaint(buffer, complete)) && complete;
            }
        }
        else {
            PaintBuffered(output, dirty, [&](HDC dc) {
                draw(dc, nullptr);
            });
        }

        ReleaseDC(parent, output);

        return complete;
    }

    bool ChildLayout::DrawChildren(HDC dc, HPAINTBUFFER buffer, const Frame* cached) const {
        // Walk back to front so overlapping controls retain their z-order.
        HWND bottom = GetWindow(GetWindow(parent, GW_CHILD), GW_HWNDLAST);

        for (HWND child = bottom; child; child = GetWindow(child, GW_HWNDPREV)) {
            if (!IsWindowVisible(child)) {
                continue;
            }

            RECT bounds {}, overlap {};
            GetWindowRect(child, &bounds);
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&bounds), 2);

            if (cached && !cached->LiveDuringResize(child)) {
                const auto item =
                    std::find_if(this->placements.begin(), this->placements.end(), [child](const Placement& move) {
                        return move.child == child;
                    });
                RECT target = bounds;
                if (item != this->placements.end()) {
                    if (item->flags & SWP_HIDEWINDOW) {
                        continue;
                    }
                    target = { item->x, item->y, item->x + item->width, item->y + item->height };
                }
                if (!IntersectRect(&overlap, &target, &this->dirty)) {
                    continue;
                }
                if (!cached->snapshot || !CopyChild(*cached->snapshot, dc, buffer, child, bounds, target)) {
                    return false;
                }
                continue;
            }

            if (!IntersectRect(&overlap, &bounds, &dirty)) {
                continue;
            }

            int saved = SaveDC(dc);

            if (!saved) {
                return false;
            }

            // WM_PRINT expects the child's origin at (0, 0). Keep the buffer's
            // existing offset and isolate each child's clip and drawing state.
            IntersectClipRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
            OffsetViewportOrgEx(dc, bounds.left, bounds.top, nullptr);

            SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(dc),
                PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
            RestoreDC(dc, saved);

            // Native GDI drawing clears alpha. Only the area occupied by this
            // control should obscure the backdrop.
            if (buffer && Frame::IsOpaqueLayer(child) && FAILED(BufferedPaintSetAlpha(buffer, &overlap, 255))) {
                return false;
            }
        }

        return true;
    }
}
