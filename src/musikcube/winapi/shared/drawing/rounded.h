#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>

namespace wtl {
    inline Gdiplus::Color Tint(COLORREF color, BYTE opacity = 255) {
        return Gdiplus::Color(opacity, GetRValue(color), GetGValue(color), GetBValue(color));
    }

    inline void RoundedBox(Gdiplus::Graphics& g, RECT r, float radius, Gdiplus::Color background,
        Gdiplus::Color edge = Gdiplus::Color::Transparent, float line = 0) {
        const float x = r.left + line / 2, y = r.top + line / 2;
        const float w = r.right - r.left - line, h = r.bottom - r.top - line;
        const float d = std::min({ w, h, 2 * radius });
        if (d <= 0) {
            return;
        }
        Gdiplus::GraphicsPath path;
        path.AddArc(x, y, d, d, 180, 90);
        path.AddArc(x + w - d, y, d, d, 270, 90);
        path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
        path.AddArc(x, y + h - d, d, d, 90, 90);
        path.CloseFigure();
        Gdiplus::SolidBrush fill(background);
        g.FillPath(&fill, &path);
        if (line > 0) {
            Gdiplus::Pen border(edge, line);
            g.DrawPath(&border, &path);
        }
    }
}
