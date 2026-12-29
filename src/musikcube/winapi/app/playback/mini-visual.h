#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <vector>
#include <string>
#include <string_view>
#include <cstdint>

namespace mini {
    /* layout uses 96 dpi units. only the window bounds, hit targets and
    meter grid need to be rounded to device pixels. */
    constexpr int Width = 312;
    constexpr int Height = 180;
    constexpr int Depth = 8;
    constexpr int Shadow = 8;
    constexpr int Rows = 15;
    constexpr int Bands = 26;

    constexpr int Inset = 16;
    constexpr int CoverSize = 74;
    constexpr int HeaderInset = 13;
    constexpr int HeaderCenter = HeaderInset + CoverSize / 2;
    constexpr int OpenSize = 29;
    constexpr int TextGap = 10;
    constexpr int TextEnd = Width - Inset - OpenSize - TextGap;

    constexpr int CornerRadius = 22;

    enum class Edge { Top, Right, Bottom, Left };
    struct Layout {
        POINT origin {};
        SIZE size {};
        POINT body {};
        float scale = 1;
        Edge edge = Edge::Bottom;
        float tip = Width / 2;
        int timeWidth = 0;
        int idleHeader = 0;

        bool Idle() const { return this->idleHeader > 0; }
        int BodyHeight() const { return this->Idle() ? this->idleHeader + 64 : Height; }
        int OpenY() const { return this->Idle() ? this->idleHeader / 2 : HeaderCenter; }
        int TransportY() const { return this->BodyHeight() - 35; }
        void MeasureTimes(const std::wstring& elapsed, const std::wstring& duration);
        int TimelineInset() const;
        RECT Control(int index) const;
        static Layout Place(RECT icon, RECT monitor, RECT work, UINT dpi, std::wstring_view idle = {});
    };

    struct Palette {
        Gdiplus::Color low, mid, high;
        float cover = 0;
    };

    /* fixed-size premultiplied squares allow an interrupted fade to become
    the next starting image without keeping a chain of previous covers. */
    struct Cover {
        static constexpr int Side = CoverSize * 2;
        Palette palette;
        std::vector<uint32_t> pixels;
        static Cover From(Gdiplus::Bitmap& image);
        void Blend(const Cover& from, const Cover& to, float progress);
    };

    enum Control { Open, Seek, Shuffle, Previous, Play, Next, Repeat, Count };

    struct Display {
        std::wstring title, artist, album, elapsed, duration;
        float position = 0;
        float trackInset = 0;
        bool playing = false, shuffle = false, repeat = false, repeatOne = false;
        bool available = false, seekable = false, glass = false;
        int hover = -1, pressed = -1;
    };

    HICON TransportIcon(Control control, bool playing, COLORREF ink, int size);
    void Outline(Gdiplus::GraphicsPath& path, const Layout& layout);
    void PaintThumbnail(
        Gdiplus::Bitmap& target, const Display& display, const Cover& cover, const std::vector<float>& levels);
    void Paint(Gdiplus::Bitmap& target, const Layout& layout, const Display& display, const Cover& cover,
        const std::vector<float>& levels);
}
