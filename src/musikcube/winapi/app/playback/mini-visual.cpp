#include "mini-visual.h"
#include <algorithm>
#include <cmath>

namespace mini {
    using namespace Gdiplus;

    namespace {
        constexpr int CaretHalfWidth = 16;
        constexpr int ScreenMargin = 4;
        constexpr int TaskbarGap = 3;
        constexpr int CoverGap = 12;
        constexpr int CoverRadius = 11;

        constexpr int TimelineY = 107;
        constexpr int TimeGap = 12;
        constexpr int TransportY = 145;
        constexpr int PlayRadius = 20;
        constexpr int Center = Width / 2;
        constexpr int SkipOffset = 61;
        constexpr int ModeInset = 32;
        constexpr int OpenCenter = Width - Inset - OpenSize / 2;
        constexpr int ButtonRadius = 18;

        const Color PanelBase(16, 25, 48);
        const Color PanelRim(94, 255, 255, 255);
        constexpr float RimWidth = 1.5f;

        constexpr RECT ButtonBox(int x, int y, int radius = ButtonRadius) {
            return { x - radius, y - radius, x + radius, y + radius };
        }

        int Round(float value) {
            return static_cast<int>(std::lround(value));
        }

        int Clamp(int value, int low, int high) {
            return std::clamp(value, low, std::max(low, high));
        }

        Color Mix(Color a, Color b, float t) {
            const auto blend = [t](int x, int y) {
                return static_cast<BYTE>(Round(x + (y - x) * t));
            };
            return Color(blend(a.GetAlpha(), b.GetAlpha()), blend(a.GetR(), b.GetR()), blend(a.GetG(), b.GetG()),
                blend(a.GetB(), b.GetB()));
        }

        Color Alpha(Color c, float opacity) {
            return Color(static_cast<BYTE>(Round(opacity * 255)), c.GetR(), c.GetG(), c.GetB());
        }

        Palette Sample(Bitmap& image) {
            /* ignore transparent padding. sampling a fixed grid bounds
            the cost even for full-resolution covers. */
            constexpr int side = 24;
            constexpr int minimumAlpha = 128;
            constexpr int sampleRadius = 10;
            struct Tone {
                int percentile;
                float minimumValue;
            };
            constexpr Tone shadow { 37, .84f }, midtone { 65, .93f }, highlight { 90, 1.f };

            Bitmap thumbnail(side, side, PixelFormat32bppARGB);
            {
                Graphics g(&thumbnail);
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                g.DrawImage(&image, 0, 0, side, side);
            }

            std::vector<Color> colors;
            colors.reserve(side * side);

            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    Color color;
                    thumbnail.GetPixel(x, y, &color);
                    if (color.GetAlpha() >= minimumAlpha) {
                        colors.push_back(color);
                    }
                }
            }

            if (colors.empty()) {
                return {};
            }

            /* choose a colorful pixel near each brightness percentile.
            lifting all channels together preserves the original hue. */
            const auto brightness = [](Color c) {
                return 3 * c.GetR() + 6 * c.GetG() + c.GetB();
            };
            std::sort(colors.begin(), colors.end(), [&](Color a, Color b) {
                return brightness(a) < brightness(b);
            });
            const auto chroma = [](Color c) {
                return std::max({ c.GetR(), c.GetG(), c.GetB() }) - std::min({ c.GetR(), c.GetG(), c.GetB() });
            };
            const auto pick = [&](Tone tone) {
                const auto start = colors.begin() + (tone.percentile - sampleRadius) * colors.size() / 100;
                const auto end = colors.begin() + ((tone.percentile + sampleRadius) * colors.size() + 99) / 100;
                const auto color = *std::max_element(start, end, [&](Color a, Color b) {
                    return chroma(a) < chroma(b);
                });
                const int peak = std::max({ color.GetR(), color.GetG(), color.GetB() });
                if (!peak) {
                    const BYTE gray = static_cast<BYTE>(Round(255 * tone.minimumValue));
                    return Color(gray, gray, gray);
                }
                const float lift = std::max(1.f, 255 * tone.minimumValue / peak);
                return Color(Round(color.GetR() * lift), Round(color.GetG() * lift), Round(color.GetB() * lift));
            };

            return { pick(shadow), pick(midtone), pick(highlight), 1 };
        }
    }

    Layout Layout::Place(RECT icon, RECT monitor, RECT work, UINT dpi) {
        Layout result;
        const float s = float(dpi) / USER_DEFAULT_SCREEN_DPI;
        result.scale = s;
        const int x = (icon.left + icon.right) / 2, y = (icon.top + icon.bottom) / 2;

        /* overflow icons can be inside the work area. prefer the taskbar's
        reserved edge, then the nearest screen edge for auto-hide. */
        if (icon.bottom <= work.top) {
            result.edge = Edge::Top;
        }
        else if (icon.top >= work.bottom) {
            result.edge = Edge::Bottom;
        }
        else if (icon.right <= work.left) {
            result.edge = Edge::Left;
        }
        else if (icon.left >= work.right) {
            result.edge = Edge::Right;
        }
        else if (work.bottom < monitor.bottom) {
            result.edge = Edge::Bottom;
        }
        else if (work.top > monitor.top) {
            result.edge = Edge::Top;
        }
        else if (work.left > monitor.left) {
            result.edge = Edge::Left;
        }
        else if (work.right < monitor.right) {
            result.edge = Edge::Right;
        }
        else {
            const int distances[] { y - monitor.top, monitor.right - x, monitor.bottom - y, x - monitor.left };
            result.edge = static_cast<Edge>(std::min_element(std::begin(distances), std::end(distances)) - distances);
        }

        const bool side = result.edge == Edge::Left || result.edge == Edge::Right;
        const int pad = Round(Shadow * s), depth = Round(Depth * s), margin = Round(ScreenMargin * s),
                  gap = Round(TaskbarGap * s);
        const int w = Round(Width * s) + (side ? depth : 0), h = Round(Height * s) + (side ? 0 : depth);
        int left = x - w / 2, top = y - h / 2;

        switch (result.edge) {
            case Edge::Top:
                top = icon.bottom + gap;
                break;
            case Edge::Bottom:
                top = icon.top - gap - h;
                break;
            case Edge::Left:
                left = icon.right + gap;
                break;
            case Edge::Right:
                left = icon.left - gap - w;
                break;
        }

        left = Clamp(left, work.left + margin, work.right - margin - w);
        top = Clamp(top, work.top + margin, work.bottom - margin - h);

        /* leave room for both shoulders of the caret before the corner. */
        constexpr float clearance = CornerRadius + CaretHalfWidth;
        result.tip = std::clamp((side ? y - top : x - left) / s, clearance, (side ? Height : Width) - clearance);
        result.size = { w + pad * 2, h + pad * 2 };
        result.origin = { left - pad, top - pad };
        result.body = { pad + (result.edge == Edge::Left ? depth : 0), pad + (result.edge == Edge::Top ? depth : 0) };
        return result;
    }

    int Layout::TimelineInset() const {
        return Inset + this->timeWidth + TimeGap;
    }

    RECT Layout::Control(int index) const {
        constexpr int seekRadius = 13;
        const int inset = this->TimelineInset();
        const RECT rects[] { ButtonBox(OpenCenter, HeaderCenter),
            { inset, TimelineY - seekRadius, Width - inset, TimelineY + seekRadius }, ButtonBox(ModeInset, TransportY),
            ButtonBox(Center - SkipOffset, TransportY), ButtonBox(Center, TransportY, PlayRadius),
            ButtonBox(Center + SkipOffset, TransportY), ButtonBox(Width - ModeInset, TransportY) };
        static_assert(std::size(rects) == Count);
        const auto& r = rects[index];
        return { this->body.x + Round(r.left * this->scale), this->body.y + Round(r.top * this->scale),
            this->body.x + Round(r.right * this->scale), this->body.y + Round(r.bottom * this->scale) };
    }

    Cover Cover::From(Bitmap& image) {
        Cover result;
        result.palette = Sample(image);
        if (!result.palette.cover) {
            return result;
        }
        result.pixels.resize(Side * Side);
        Bitmap target(Side, Side, Side * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(result.pixels.data()));
        Graphics g(&target);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        const float factor = Side / float(std::max(image.GetWidth(), image.GetHeight()));
        const float w = image.GetWidth() * factor, h = image.GetHeight() * factor;
        ImageAttributes attributes;
        attributes.SetWrapMode(WrapModeTileFlipXY);
        g.DrawImage(&image, RectF((Side - w) / 2, (Side - h) / 2, w, h), 0.f, 0.f, float(image.GetWidth()),
            float(image.GetHeight()), UnitPixel, &attributes);
        return result;
    }

    void Cover::Blend(const Cover& from, const Cover& to, float t) {
        const auto& a = from.palette;
        const auto& b = to.palette;
        this->palette = { Mix(a.low, b.low, t), Mix(a.mid, b.mid, t), Mix(a.high, b.high, t),
            a.cover + (b.cover - a.cover) * t };
        if (!this->palette.cover) {
            this->pixels.clear();
            return;
        }
        this->pixels.resize(Side * Side);
        const auto* first = reinterpret_cast<const BYTE*>(from.pixels.data());
        const auto* last = reinterpret_cast<const BYTE*>(to.pixels.data());
        auto* out = reinterpret_cast<BYTE*>(this->pixels.data());

        /* interpolate premultiplied channels directly. drawing two translucent
        layers over each other would let the background through at halfway. */
        constexpr int unit = 256;
        const int weight = Round(t * unit);
        for (size_t i = 0; i < this->pixels.size() * 4; ++i) {
            out[i] = static_cast<BYTE>(((from.pixels.empty() ? 0 : first[i]) * (unit - weight) +
                                           (to.pixels.empty() ? 0 : last[i]) * weight + unit / 2) /
                unit);
        }
    }

    void Outline(GraphicsPath& path, const Layout& layout) {
        constexpr float r = CornerRadius, w = Width, h = Height;
        constexpr float shoulder = 8, crown = 6;

        /* walk clockwise. the same curve follows any taskbar edge when
        its control points are measured along the edge and outwards. */
        const auto edge = [&](Edge side, PointF start, PointF end, float dx, float dy) {
            if (side == layout.edge) {
                const float tip = layout.tip;
                const float x = dx ? tip : start.X, y = dy ? tip : start.Y;
                const auto point = [&](float along, float out) {
                    return PointF(x + along * dx + out * dy, y + along * dy - out * dx);
                };
                path.AddLine(start, point(-CaretHalfWidth, 0));
                path.AddBezier(point(-CaretHalfWidth, 0), point(-shoulder, 0), point(-crown, Depth), point(0, Depth));
                path.AddBezier(point(0, Depth), point(crown, Depth), point(shoulder, 0), point(CaretHalfWidth, 0));
                path.AddLine(point(CaretHalfWidth, 0), end);
            }
            else {
                path.AddLine(start, end);
            }
        };
        edge(Edge::Top, { r, 0 }, { w - r, 0 }, 1, 0);
        path.AddArc(w - 2 * r, 0.f, 2 * r, 2 * r, 270.f, 90.f);
        edge(Edge::Right, { w, r }, { w, h - r }, 0, 1);
        path.AddArc(w - 2 * r, h - 2 * r, 2 * r, 2 * r, 0.f, 90.f);
        edge(Edge::Bottom, { w - r, h }, { r, h }, -1, 0);
        path.AddArc(0.f, h - 2 * r, 2 * r, 2 * r, 90.f, 90.f);
        edge(Edge::Left, { 0, h - r }, { 0, r }, 0, -1);
        path.AddArc(0.f, 0.f, 2 * r, 2 * r, 180.f, 90.f);
        path.CloseFigure();
    }

    namespace {
        void Panel(Graphics& g, GraphicsPath& path, bool transparent) {
            constexpr float glassOpacity = .74f;
            const Color shadowInk(9, 0, 0, 12);

            /* the layered surface owns the continuous shadow and outline,
            including the caret. the system backdrop sits beneath it. */
            for (int radius = Shadow - 1; radius > 0; --radius) {
                Pen shadow(shadowInk, float(radius * 2));
                g.DrawPath(&shadow, &path);
            }

            SolidBrush base(transparent ? Alpha(PanelBase, glassOpacity) : PanelBase);
            g.FillPath(&base, &path);
        }

        void Glass(Graphics& g, GraphicsPath& path, const Palette& p) {
            constexpr float defaultTint = .18f, albumTint = .48f;
            constexpr float edgeOpacity = .22f, centerOpacity = .16f, footOpacity = .03f;
            constexpr float glowOpacity = .33f, sheenOpacity = .08f;
            constexpr int glowCenter = Inset + CoverSize / 2;
            constexpr int glowRadius = Width / 2;
            const Color coolBlue(57, 115, 174);
            const PointF top(0, -Depth), bottom(0, Height + Depth);

            /* increase the tint with the cover's opacity. keep the lower
            edge cool and dark so the white controls stay legible. */
            const float tint = defaultTint + (albumTint - defaultTint) * p.cover;
            LinearGradientBrush wash(top, bottom, p.mid, p.low);
            Color colors[] { Alpha(p.mid, tint), Alpha(Mix(p.high, p.low, p.cover), edgeOpacity),
                Alpha(coolBlue, centerOpacity), Alpha(coolBlue, footOpacity) };
            constexpr float stops[] { 0, .35f, .66f, 1 };
            wash.SetInterpolationColors(colors, stops, std::size(stops));
            g.FillPath(&wash, &path);

            GraphicsPath circle;
            circle.AddEllipse(glowCenter - glowRadius, -glowRadius, 2 * glowRadius, 2 * glowRadius);
            PathGradientBrush glow(&circle);
            const auto highlight = Mix(p.low, p.high, p.cover);
            glow.SetCenterColor(Alpha(highlight, glowOpacity));
            Color outside = Alpha(highlight, 0);
            int count = 1;
            glow.SetSurroundColors(&outside, &count);
            g.SetClip(&path);
            g.FillPath(&glow, &circle);

            LinearGradientBrush sheen(top, bottom, Alpha(Color::White, sheenOpacity), Alpha(Color::White, 0));
            g.FillPath(&sheen, &path);
        }

        enum class Surface { Tray, Taskbar };

        void Meter(Graphics& g, RECT bounds, float scale, Surface surface, const Palette& p,
            const std::vector<float>& levels) {
            const auto state = g.Save();
            g.ResetTransform();
            g.SetSmoothingMode(SmoothingModeNone);

            constexpr int trayInset = 10;
            constexpr float trayDepth = 2.f / 3.f;
            const bool preview = surface == Surface::Taskbar;
            const int top = preview ? bounds.top : bounds.top + Round(trayInset * scale);
            const int bottom = preview ? bounds.bottom : bounds.top + Round((bounds.bottom - bounds.top) * trayDepth);

            /* keep every cell the same height. in the thumbnail, spread
            spare pixels across the gaps so the grid reaches both edges. */
            constexpr int cellGap = 2;
            const int gap = std::max(1, Round(cellGap * scale));
            const int height = std::max(1, Round(float(bottom - top) / Rows) - gap);
            const float rowPitch = preview ? float(bottom - top - height) / (Rows - 1) : float(height + gap);
            const float pitch = float(bounds.right - bounds.left) / Bands;

            constexpr float fullStrength = .78f, fadeExponent = 2.f;
            constexpr float previewFloor = .18f, fadeDepth = 1.f / 3.f;
            constexpr float tintStart = .52f, tintSpan = .5f;
            constexpr float edgeAlpha = .15f;
            constexpr float litAlpha = .83f, idleAlpha = .08f;
            constexpr float peakCenter = .69f, peakSpread = .17f;
            SolidBrush brush(Color::Transparent);

            /* fade through the cells in the last third of the thumbnail.
            fading by row alone would erase the entire bottom cell. */
            const float fadeStart = bottom - (bottom - top) * fadeDepth;
            LinearGradientBrush fade(PointF(0, fadeStart), PointF(0, float(bottom)), Color::White, Color::Transparent);
            fade.SetWrapMode(WrapModeTileFlipY);

            for (int row = 0; row < Rows; ++row) {
                const float h = row / float(Rows - 1);
                const float vertical =
                    std::clamp(std::pow(h / fullStrength, fadeExponent), preview ? previewFloor : 0.f, 1.f);
                const float ramp = 2 * std::clamp((h - tintStart) / tintSpan, 0.f, 1.f);
                const auto color = ramp < 1 ? Mix(p.low, p.mid, ramp) : Mix(p.mid, p.high, ramp - 1);
                const int y = bottom - height - Round(row * rowPitch);
                for (int band = 0; band < Bands; ++band) {
                    const float u = (float(band) / Bands - peakCenter) / peakSpread;
                    const float opacity = vertical * (edgeAlpha + (1 - edgeAlpha) * std::exp(-u * u));
                    const bool lit = band < int(levels.size()) && row < std::ceil(levels[band] * Rows);
                    const int x = Round(band * pitch);
                    const int width = Round((band + 1) * pitch) - x - gap;
                    const auto ink = Alpha(color, opacity * (lit ? litAlpha : idleAlpha));
                    if (preview && y >= fadeStart) {
                        fade.SetLinearColors(ink, Alpha(color, 0));
                        g.FillRectangle(&fade, bounds.left + x, y, width, std::min(height, bottom - 1 - y));
                    }
                    else {
                        brush.SetColor(ink);
                        g.FillRectangle(&brush, bounds.left + x, y, width, height);
                    }
                }
            }
            g.Restore(state);
        }

        struct TextStyle {
            const wchar_t* face;
            float size;
            float height;
            BYTE opacity = 255;
            bool centered = false;
        };

        constexpr TextStyle Title { L"Segoe UI Semibold", 16, 21 };
        constexpr TextStyle Artist { L"Segoe UI Semibold", 13, 18 };
        constexpr TextStyle Album { L"Segoe UI", 12, 17, 204 };
        constexpr TextStyle Time { Artist.face, 12, 16, 235, true };

        void Text(Graphics& g, const std::wstring& label, const TextStyle& style, float x, float y, float width) {
            Font font(style.face, style.size, FontStyleRegular, UnitPixel);
            const RectF box(x, y, width, style.height);
            StringFormat format(StringFormat::GenericTypographic());
            format.SetFormatFlags(StringFormatFlagsNoWrap);
            format.SetTrimming(StringTrimmingEllipsisCharacter);
            format.SetAlignment(style.centered ? StringAlignmentCenter : StringAlignmentNear);
            format.SetLineAlignment(StringAlignmentCenter);
            SolidBrush ink(Color(style.opacity, 255, 255, 255));
            g.DrawString(label.c_str(), -1, &font, box, &format, &ink);
        }

        void Header(Graphics& g, const Display& d, const Cover& art, float end = TextEnd) {
            const float progress = art.palette.cover;
            if (!art.pixels.empty() && progress > 0) {
                Bitmap bitmap(Cover::Side, Cover::Side, Cover::Side * 4, PixelFormat32bppPARGB,
                    reinterpret_cast<BYTE*>(const_cast<uint32_t*>(art.pixels.data())));
                const float side = CoverSize * progress, top = HeaderCenter - side / 2, r = 2 * CoverRadius * progress;
                GraphicsPath clip;
                clip.AddArc(float(Inset), top, r, r, 180.f, 90.f);
                clip.AddArc(Inset + side - r, top, r, r, 270.f, 90.f);
                clip.AddArc(Inset + side - r, top + side - r, r, r, 0.f, 90.f);
                clip.AddArc(float(Inset), top + side - r, r, r, 90.f, 90.f);
                clip.CloseFigure();
                TextureBrush sleeve(&bitmap, WrapModeClamp);
                sleeve.TranslateTransform(Inset, top);
                sleeve.ScaleTransform(side / Cover::Side, side / Cover::Side);
                g.FillPath(&sleeve, &clip);
            }

            /* center only the lines with metadata. the artwork can slide
            the block horizontally without moving the timeline below it. */
            constexpr float titleSpacing = 3, creditSpacing = 1;
            const bool artist = !d.artist.empty(), album = !d.album.empty();
            const float blockHeight = Title.height + (artist || album ? titleSpacing : 0) +
                (artist ? Artist.height : 0) + (artist && album ? creditSpacing : 0) + (album ? Album.height : 0);
            const float x = Inset + progress * (CoverSize + CoverGap);
            const float width = end - x;
            float top = HeaderCenter - blockHeight / 2;

            Text(g, d.title, Title, x, top, width);
            top += Title.height + titleSpacing;

            if (artist) {
                Text(g, d.artist, Artist, x, top, width);
                top += Artist.height + creditSpacing;
            }

            if (album) {
                Text(g, d.album, Album, x, top, width);
            }
        }

        void Button(Graphics& g, const Display& d, Control index, float x, float y, float radius) {
            constexpr BYTE pressedAlpha = 72, hoverAlpha = 46, openAlpha = 26;
            const BYTE opacity = d.pressed == index ? pressedAlpha
                : d.hover == index                  ? hoverAlpha
                : index == Open                     ? openAlpha
                                                    : 0;
            const RectF bounds(x - radius, y - radius, 2 * radius, 2 * radius);
            SolidBrush brush(Color(opacity, 255, 255, 255));
            g.FillEllipse(&brush, bounds);
        }

        void Chevron(Graphics& g, const Display& d) {
            constexpr float arrowWidth = 2.1f;
            Button(g, d, Open, OpenCenter, HeaderCenter, OpenSize / 2.f);

            Pen arrow(Color::White, arrowWidth);
            arrow.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawLine(&arrow, OpenCenter - 3, HeaderCenter - 5, OpenCenter + 2, HeaderCenter);
            g.DrawLine(&arrow, OpenCenter + 2, HeaderCenter, OpenCenter - 3, HeaderCenter + 5);
        }

        void Timeline(Graphics& g, const Layout& layout, const Display& d) {
            constexpr float timeTop = TimelineY - Time.height / 2;
            constexpr float trackHeight = 4, thumbHeight = 8, hoverHeight = 10;
            constexpr float thumbExtension = 1;
            const Color channel(32, 255, 255, 255);
            const Color elapsed(177, 213, 255);
            const Color thumb(220, 255, 255, 255);

            const float width = float(layout.timeWidth);
            Text(g, d.elapsed, Time, Inset, timeTop, width);
            Text(g, d.duration, Time, Width - Inset - width, timeTop, width);

            /* the native trackbar reserves space at both ends for its
            thumb. use the same range when drawing the playback position. */
            const float start = layout.TimelineInset() + d.trackInset;
            const float end = Width - start;
            const float marker = start + (end - start) * d.position;
            Pen line(channel, trackHeight);
            line.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            g.DrawLine(&line, start, float(TimelineY), end, float(TimelineY));

            if (d.seekable) {
                line.SetColor(elapsed);
                g.DrawLine(&line, start, float(TimelineY), marker, float(TimelineY));
                line.SetWidth(d.hover == Seek || d.pressed == Seek ? hoverHeight : thumbHeight);
                line.SetColor(thumb);
                g.DrawLine(&line, marker - thumbExtension, float(TimelineY), marker + thumbExtension, float(TimelineY));
            }
        }

        void Transport(Graphics& g, const Display& d) {
            constexpr float y = TransportY;
            constexpr float hoverRadius = ButtonRadius - 1;
            constexpr float playHoverPadding = 2;
            constexpr float modeStroke = 1.9f;
            constexpr BYTE disabledAlpha = 110, inactiveAlpha = 135;
            const Color active(150, 201, 255);
            const Color white(d.available ? 255 : disabledAlpha, 255, 255, 255);
            const Color inactive(d.available ? inactiveAlpha : disabledAlpha, 255, 255, 255);
            const Color playInk(25, 34, 58);

            Button(g, d, Shuffle, ModeInset, y, hoverRadius);
            Button(g, d, Previous, Center - SkipOffset, y, hoverRadius);
            Button(g, d, Next, Center + SkipOffset, y, hoverRadius);
            Button(g, d, Repeat, Width - ModeInset, y, hoverRadius);
            Button(g, d, Play, Center, y, PlayRadius + playHoverPadding);

            SolidBrush fill(white);
            constexpr float triangleAspect = .86f, triangleStroke = 2.f;
            constexpr float skipSpacing = 5.5f, skipHalfHeight = 6, playHalfHeight = 9;
            auto triangle = [&](float cx, float direction, float half) {
                const PointF points[] { { cx - direction * half * triangleAspect, y - half },
                    { cx + direction * half * triangleAspect, y },
                    { cx - direction * half * triangleAspect, y + half } };
                g.FillPolygon(&fill, points, std::size(points));
                Color outline;
                fill.GetColor(&outline);
                Pen border(outline, triangleStroke);
                border.SetLineJoin(LineJoinRound);
                g.DrawPolygon(&border, points, std::size(points));
            };

            for (float delta : { -skipSpacing, skipSpacing }) {
                triangle(Center - SkipOffset + delta, -1, skipHalfHeight);
                triangle(Center + SkipOffset + delta, 1, skipHalfHeight);
            }

            g.FillEllipse(&fill, Center - PlayRadius, TransportY - PlayRadius, 2 * PlayRadius, 2 * PlayRadius);
            fill.SetColor(playInk);
            if (d.playing) {
                constexpr int barOffset = 4, barHalfHeight = 6, barWidth = 5;
                Pen pause(playInk, barWidth);
                pause.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
                g.DrawLine(&pause, Center - barOffset, TransportY - barHalfHeight, Center - barOffset,
                    TransportY + barHalfHeight);
                g.DrawLine(&pause, Center + barOffset, TransportY - barHalfHeight, Center + barOffset,
                    TransportY + barHalfHeight);
            }
            else {
                triangle(Center + 1, 1, playHalfHeight);
            }

            /* draw both mode glyphs around a local origin. changing the
            button spacing then only moves the transform. */
            Pen stroke(d.shuffle ? active : inactive, modeStroke);
            stroke.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            stroke.SetLineJoin(LineJoinRound);
            const auto origin = g.Save();
            g.TranslateTransform(ModeInset, y);

            for (int sign : { -1, 1 }) {
                const int y1 = sign * 4, y2 = -sign * 4;
                g.DrawBezier(&stroke, -8, y1, 1, y1, -1, y2, 8, y2);
                g.DrawLine(&stroke, 6, y2 - 2, 8, y2);
                g.DrawLine(&stroke, 6, y2 + 2, 8, y2);
            }

            g.TranslateTransform(Width - 2 * ModeInset, 0);
            stroke.SetColor(d.repeat ? active : inactive);
            for (int sign : { -1, 1 }) {
                auto state = g.Save();
                if (sign == -1) {
                    g.RotateTransform(180);
                }
                g.DrawBezier(&stroke, -8, 0, -8, -4, -7, -4, -4, -4);
                g.DrawLine(&stroke, -4, -4, 5, -4);
                g.DrawLine(&stroke, 3, -6, 5, -4);
                g.DrawLine(&stroke, 3, -2, 5, -4);
                g.Restore(state);
            }
            if (d.repeatOne) {
                g.DrawLine(&stroke, 8, -5, 10, -6);
                g.DrawLine(&stroke, 10, -6, 10, -1);
            }
            g.Restore(origin);
        }
    }

    void Layout::MeasureTimes(const std::wstring& elapsed, const std::wstring& duration) {
        Bitmap target(1, 1, PixelFormat32bppPARGB);
        Graphics g(&target);
        g.ScaleTransform(this->scale, this->scale);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        Font font(Time.face, Time.size, FontStyleRegular, UnitPixel);
        StringFormat format(StringFormat::GenericTypographic());
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        const auto measure = [&](const std::wstring& text) {
            RectF box;
            g.MeasureString(text.c_str(), -1, &font, PointF(), &format, &box);
            return box.Width;
        };

        /* both ends need room for the widest time the clock can show.
        keep the slider still when a narrow digit rolls over. */
        float width = std::max(measure(elapsed), measure(duration));
        auto sample = elapsed.size() >= duration.size() ? elapsed : duration;
        for (wchar_t digit = L'0'; digit <= L'9'; ++digit) {
            for (auto& c : sample) {
                if (c >= L'0' && c <= L'9') {
                    c = digit;
                }
            }
            width = std::max(width, measure(sample));
        }
        this->timeWidth = static_cast<int>(std::ceil(width));
    }

    HICON TransportIcon(Control control, bool playing, COLORREF ink, int size) {
        /* Explorer owns the button strip. draw at its small-icon size,
        with the play or pause symbol cut out of the center disc. */
        constexpr float designSize = 16;
        Bitmap bitmap(size, size, PixelFormat32bppPARGB);
        {
            Graphics g(&bitmap);
            g.Clear(Color::Transparent);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.TranslateTransform((size - 1) / 2.f, (size - 1) / 2.f);
            g.ScaleTransform(size / designSize, size / designSize);
            Color color;
            color.SetFromCOLORREF(ink);
            SolidBrush brush(color);

            if (control == Play) {
                constexpr int radius = 7;
                g.FillEllipse(&brush, -radius, -radius, 2 * radius, 2 * radius);
                g.SetCompositingMode(CompositingModeSourceCopy);
                brush.SetColor(Color(0, 0, 0, 0));
                if (playing) {
                    g.FillRectangle(&brush, -3, -3, 2, 7);
                    g.FillRectangle(&brush, 1, -3, 2, 7);
                }
                else {
                    const PointF play[] { { -2, -4 }, { 4, 0 }, { -2, 4 } };
                    g.FillPolygon(&brush, play, std::size(play));
                }
            }
            else {
                if (control == Previous) {
                    g.ScaleTransform(-1, 1);
                }
                const PointF skip[] { { -6, -5 }, { 2, 0 }, { -6, 5 } };
                g.FillPolygon(&brush, skip, std::size(skip));
                Pen bar(color, 2.5f);
                bar.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
                g.DrawLine(&bar, 4, -4, 4, 4);
            }
        }
        HICON result = nullptr;
        bitmap.GetHICON(&result);
        return result;
    }

    void PaintThumbnail(Bitmap& target, const Display& display, const Cover& cover, const std::vector<float>& levels) {
        Graphics g(&target);
        g.Clear(PanelBase);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const int width = target.GetWidth(), height = target.GetHeight();

        /* Explorer owns the backdrop. fit the popup's glow and color wash
        to its bitmap, then draw the text and artwork at a uniform scale. */
        const auto state = g.Save();
        g.ScaleTransform(float(width) / Width, float(height) / Height);
        GraphicsPath path;
        path.AddRectangle(Rect(0, 0, Width, Height));
        Glass(g, path, cover.palette);
        g.Restore(state);

        /* center the header within the actual preview. a single scale keeps
        the sleeve square and lets wider previews show longer titles. */
        constexpr float preferredWidth = 224;
        constexpr float headerHeight = HeaderCenter * 2;
        const float scale = std::min(width / preferredWidth, height / headerHeight);

        Meter(g, { 0, 0, width, height }, scale, Surface::Taskbar, cover.palette, levels);

        g.TranslateTransform(0.f, (height - headerHeight * scale) / 2);
        g.ScaleTransform(scale, scale);
        Header(g, display, cover, width / scale - Inset);
    }

    void Paint(Bitmap& target, const Layout& layout, const Display& display, const Cover& cover,
        const std::vector<float>& levels) {
        Graphics g(&target);
        g.Clear(Color::Transparent);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.TranslateTransform(float(layout.body.x), float(layout.body.y));
        g.ScaleTransform(layout.scale, layout.scale);
        GraphicsPath path;
        Outline(path, layout);
        Panel(g, path, display.glass);
        Glass(g, path, cover.palette);

        const RECT body { layout.body.x, layout.body.y, layout.body.x + Round(Width * layout.scale),
            layout.body.y + Round(Height * layout.scale) };
        Meter(g, body, layout.scale, Surface::Tray, cover.palette, levels);

        Header(g, display, cover);
        Chevron(g, display);
        Timeline(g, layout, display);
        Transport(g, display);
        g.ResetClip();
        Pen rim(PanelRim, RimWidth);
        g.DrawPath(&rim, &path);
    }
}
