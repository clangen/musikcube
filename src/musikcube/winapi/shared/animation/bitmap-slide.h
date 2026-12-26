#pragma once

#include "drawing/buffered-paint.h"
#include <algorithm>
#include <cmath>

namespace wtl {
    // A horizontal slide over a single drawing. The owner supplies the final
    // layout and drives the clock, so the same offset can be used for input.
    class BitmapSlide {
    public:
        int Offset() const { return offset; }

        // A positive distance starts the content to the right of its final
        // position. Repeated commands continue from the current visible frame.
        bool Start(int distance) {
            const int remaining = offset + distance;
            Stop();
            if (!remaining) {
                return false;
            }

            offset = travel = remaining;
            return true;
        }

        bool Advance(double progress) {
            offset = static_cast<int>(std::lround(travel * (1.0 - progress)));
            if (!offset) {
                Stop();
            }
            return offset != 0;
        }

        // Content changes can refresh the drawing without restarting the clock.
        void Invalidate() {
            buffer.Reset();
            captured = {};
        }

        void Stop() {
            Invalidate();
            offset = travel = 0;
        }

        // Paint the union of the starting and ending views once. Subsequent
        // frames move the source rectangle through that bitmap. Return false
        // to request a normal repaint if the buffer is unavailable.
        template<typename Painter> bool Paint(HDC output, const RECT& view, Painter&& draw) {
            if (!offset || !output || IsRectEmpty(&view)) {
                return false;
            }

            RECT canvas = view;
            canvas.left -= std::max(0, travel);
            canvas.right -= std::min(0, travel);
            if (!EqualRect(&captured, &canvas)) {
                const auto render = [&](HDC dc) {
                    draw(dc, canvas);
                };
                if (!buffer.Capture(output, canvas, render)) {
                    captured = {};
                    return false;
                }
                captured = canvas;
            }

            return buffer.CopyTo(output, view, offset);
        }

    private:
        PaintBuffer buffer;
        RECT captured {};
        int offset = 0;
        int travel = 0;
    };
}
