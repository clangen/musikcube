#include "app/library/track-placeholders.h"
#include <array>
#undef NDEBUG
#include <cassert>

namespace {
    constexpr int CellWidth = 160;
    constexpr int Height = 24;
    using Widths = std::array<int, 7>;
    constexpr RECT bounds { 0, 0, CellWidth * 7, Height };

    Widths PaintRow(HDC dc, int row, COLORREF background, wtl::DisplayScale scale) {
        SetDCBrushColor(dc, background);
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        TrackPlaceholders pills(row, scale);
        Widths widths {};
        for (int i = 0; i < widths.size(); ++i) {
            pills.Add(i, { i * CellWidth + 4, 0, (i + 1) * CellWidth - 4, Height });
        }
        pills.Draw(dc);

        // Only time ends at the right inset. Track numbers stay on the left.
        for (int i = 0; i < widths.size(); ++i) {
            const int start = i * CellWidth;
            int first = CellWidth;
            int last = -1;
            for (int x = 0; x < CellWidth; ++x) {
                if (GetPixel(dc, start + x, Height / 2) != background) {
                    first = std::min(first, x);
                    last = x;
                    ++widths[i];
                }
            }
            assert(widths[i] > 5 && widths[i] == last - first + 1);
            assert(first >= 4 && last < CellWidth - 4);
            assert(i == 5 ? last == CellWidth - 5 : first == 4);
        }
        return widths;
    }
}

int main() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, bounds.right, bounds.bottom);
    assert(dc && bitmap);
    HGDIOBJ previous = SelectObject(dc, bitmap);

    const wtl::DisplayScale normal(96);
    const auto surface = RGB(255, 255, 255);
    SetTextColor(dc, RGB(0, 0, 0));
    const auto first = PaintRow(dc, 0, surface, normal);
    const auto second = PaintRow(dc, 1, surface, normal);
    for (int i = 0; i < first.size(); ++i) {
        const bool fixed = i == 0 || i == 5 || i == 6;
        assert((first[i] == second[i]) == fixed);
    }
    // A reconnect changes the background tint without moving the placeholders.
    assert(PaintRow(dc, 0, RGB(245, 220, 215), normal) == first);
    assert(PaintRow(dc, 0, surface, normal) == first);
    assert(PaintRow(dc, 0, surface, wtl::DisplayScale(144))[1] == 72);

    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    Gdiplus::GdiplusShutdown(token);
}
