#pragma once

#include <musikcore/playback.h>
#include <charconv>
#include <optional>
#include <string_view>

namespace command {
    inline constexpr std::string_view Status = "status";

    struct PlaybackCommand {
        mc_playback_command control;
        double value {};
    };

    /* the CLI and the daemon accept the same names for SDK playback controls. */
    inline std::optional<PlaybackCommand> parsePlayback(std::string_view request) {
        constexpr std::string_view volumePrefix = "volume ";
        if (request.starts_with(volumePrefix)) {
            const auto value = request.substr(volumePrefix.size());
            const auto end = value.data() + value.size();
            unsigned int percent {};
            const auto parsed = std::from_chars(value.data(), end, percent);
            if (parsed.ec != std::errc() || parsed.ptr != end || percent > 100) {
                return std::nullopt;
            }
            return PlaybackCommand {
                .control = MC_PLAYBACK_SET_VOLUME,
                .value = percent / 100.0,
            };
        }

        static constexpr struct {
            std::string_view name;
            mc_playback_command control;
        } commands[] = {
            { "play", MC_PLAYBACK_RESUME },
            { "pause", MC_PLAYBACK_PAUSE },
            { "play-pause", MC_PLAYBACK_TOGGLE_PAUSE },
            { "stop", MC_PLAYBACK_STOP },
            { "next", MC_PLAYBACK_NEXT },
            { "previous", MC_PLAYBACK_PREVIOUS },
            { "seek-forward", MC_PLAYBACK_SEEK_FORWARD },
            { "seek-back", MC_PLAYBACK_SEEK_BACK },
        };
        for (const auto& command : commands) {
            if (command.name == request) {
                return PlaybackCommand {
                    .control = command.control,
                };
            }
        }
        return std::nullopt;
    }
}
