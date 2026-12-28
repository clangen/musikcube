#pragma once

#include "playback-panel.h"
#include "shared/layout/display-scale.h"
#include "shared/layout/linear-layout.h"
#include "shared/layout/measure.h"
#include <algorithm>
#include <cmath>

namespace TransportLayout {
    constexpr int CompactThreshold = 300;
    constexpr int CompactSeekTop = 88;
    constexpr int SeekHeight = 22;
    constexpr int CompactHeight = CompactSeekTop + SeekHeight + 5;

    inline void Arrange(wtl::ChildLayout& layout, RECT bounds, wtl::DisplayScale scale, HWND coverView, HWND visualizer,
        PlaybackPanel& transport, double coverReveal, bool flipped) {
        using Box = wtl::LinearLayout;
        using wtl::Visibility;
        const auto pixels = [scale](int logical) {
            return scale.Pixels(logical);
        };

        const int width = bounds.right - bounds.left;
        const bool compact = scale.Logical(width) < CompactThreshold;
        const int left = bounds.left + pixels(4);
        const int right = std::max<int>(left, bounds.right - pixels(4));
        const int gridHeight = pixels(50);
        const int coverSize = std::min(gridHeight, (right - left) / 4);
        const int gap = pixels(8);
        const int coverWidth = static_cast<int>(std::lround(coverSize * coverReveal));
        const int coverSpace = static_cast<int>(std::lround((coverSize + gap) * coverReveal));

        /* keep the grid anchored as the cover opens. in a compact floating
        window the artwork and buttons share the entire first row. */
        const int gridWidth = std::clamp(compact ? right - left - coverSpace : width / 3, 0, pixels(160));
        const int gridLeft = flipped ? right - gridWidth : left;
        const int gridTop = bounds.top + pixels(compact ? 3 : 6);
        const int buttonGap = pixels(2);
        const auto buttonRow = [buttonGap](HWND first, HWND second, HWND third, HWND fourth) {
            auto row = Box::Row(buttonGap,
                {
                    Box::Control(first, Visibility::Visible).Flex(),
                    Box::Control(second, Visibility::Visible).Flex(),
                    Box::Control(third, Visibility::Visible).Flex(),
                    Box::Control(fourth, Visibility::Visible).Flex(),
                });
            row.Flex();
            return row;
        };

        auto grid = Box::Column(buttonGap,
            {
                buttonRow(transport.shuffle, transport.repeat, transport.mute, visualizer),
                buttonRow(transport.previous, transport.playPause, transport.stop, transport.next),
            });
        grid.Arrange(layout, { gridLeft, gridTop, gridLeft + gridWidth, gridTop + gridHeight });

        const int coverLeft = flipped ? left : compact ? right - coverWidth : gridLeft + gridWidth + gap;
        layout.Place(coverView, coverLeft, gridTop, coverWidth, coverSize,
            coverWidth > 0 ? Visibility::Visible : Visibility::Gone);

        /* the compact layout puts both text and timeline below the grid.
        the volume controls stay centered even when the credits disappear. */
        const int infoLeft = compact ? left + pixels(2) : coverLeft + coverSpace;
        const int infoRight = flipped && !compact ? gridLeft - gap : right;
        const int available = compact ? right - left : infoRight - infoLeft;
        const int labelWidth = wtl::CaptionWidth(transport.volumeLabel);
        const int percentWidth = wtl::TextMetrics(transport.volumePercent).Width(L"100%");
        const int gapWidth = pixels(4);
        const int room = std::max(0, available - labelWidth - percentWidth - 3 * gapWidth);
        const int volumeWidth = std::min(room, std::clamp(available / 3, pixels(24), pixels(76)));
        const int volumeCenter = bounds.top + pixels(compact ? 73 : 20);
        const auto field = [&](HWND control, int fieldWidth, int fieldHeight) {
            return Box::Control(control, Visibility::Visible)
                .Width(fieldWidth)
                .Height(pixels(fieldHeight))
                .Align(Box::Alignment::Center);
        };

        RECT text {};
        auto information = Box::Row(gapWidth,
            {
                Box::Region(text).Flex(),
                field(transport.volumeLabel, labelWidth, 16),
                field(transport.volume, volumeWidth, 20),
                field(transport.volumePercent, percentWidth, 16),
            });
        information.Arrange(layout, { infoLeft, volumeCenter - pixels(10), infoRight, volumeCenter + pixels(10) });

        const int seekTop = bounds.top + pixels(compact ? CompactSeekTop : 35);
        const bool showCredits = transport.playingId || transport.loadingTrack;
        text.top = showCredits ? bounds.top + pixels(compact ? 54 : 5) : volumeCenter - pixels(8);
        text.bottom = seekTop;
        auto captions = Box::Column(compact ? pixels(1) : 0,
            {
                Box::Control(transport.nowPlaying, Visibility::Visible).Height(pixels(16)),
                Box::Control(transport.credits, showCredits ? Visibility::Visible : Visibility::Gone)
                    .Height(pixels(compact ? 15 : 14)),
            });
        captions.Arrange(layout, text);

        /* both clocks must fit the end of the track. reserve the digit
        count up front so dragging across a minute never moves the bar. */
        constexpr int secondsLength = 3;
        const auto sample = std::wstring(std::max(1, transport.ClockLength() - secondsLength), L'8') + L":88";
        const int clockWidth = wtl::TextMetrics(transport.elapsed).Width(sample) + gapWidth;
        auto timeline = Box::Row(0,
            {
                Box::Control(transport.elapsed, Visibility::Visible).Width(clockWidth),
                Box::Control(transport.position, Visibility::Visible).Flex(),
                Box::Control(transport.durationLabel, Visibility::Visible).Width(clockWidth),
            });
        timeline.Arrange(layout, { infoLeft, seekTop, infoRight, seekTop + pixels(SeekHeight) });
    }
}
