#pragma once

#include "shared/layout/display-scale.h"
#include "track-sort.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>

// Collect all the pills for one row so the list only needs one GDI+ fill.
class TrackPlaceholders {
public:
    TrackPlaceholders(int row, wtl::DisplayScale scale)
    : row(row)
    , scale(scale) {}

    void Add(int column, const RECT& cell) {
        const int width = std::min<int>(scale.Pixels(Width(column)), cell.right - cell.left);
        const int height = std::min<int>(scale.Pixels(5), cell.bottom - cell.top);
        if (width <= 0 || height <= 0) {
            return;
        }

        const int x = column == TrackSortRows::TimeColumn ? cell.right - width : cell.left;
        const int y = cell.top + (cell.bottom - cell.top - height) / 2;
        const int cap = std::min(width, height);
        path.AddArc(x, y, cap, height, 90, 180);
        path.AddArc(x + width - cap, y, cap, height, 270, 180);
        path.CloseFigure();
    }

    void Draw(HDC dc) const {
        const auto text = GetTextColor(dc);
        Gdiplus::SolidBrush fill(Gdiplus::Color(64, GetRValue(text), GetGValue(text), GetBValue(text)));
        Gdiplus::Graphics graphics(dc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        graphics.FillPath(&fill, &path);
    }

private:
    // Match AppKit's widths. Derive them from the display row so scrolling,
    // repainting and reconnecting never change the shape of a missing cell.
    int Width(int column) const {
        switch (column) {
            case 0: // Track number
                return 14;
            case TrackSortRows::TitleColumn:
                return 48 + row % 7 * 9;
            case 2: // Artist
                return 26 + (row + 2) % 5 * 8;
            case TrackSortRows::TimeColumn:
                return 35;
            case TrackSortRows::RatingColumn:
                return 52;
            default: // Album and genre
                return 30 + (row + 4) % 5 * 9;
        }
    }

    int row;
    wtl::DisplayScale scale;
    Gdiplus::GraphicsPath path;
};
