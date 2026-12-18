#include <musikcore/net/ServerWebSocketProtocol.h>
#include "WebSocketJson.h"

#include <algorithm>
#include <array>
#include <charconv>

using nlohmann::json;

namespace wire = musik::core::net::server_websocket;

namespace websocket_json {
    static json playbackStateToJson(mc_playback_transport_state state) {
        switch (state) {
            case MC_PLAYBACK_PLAYING: return wire::state::playing;
            case MC_PLAYBACK_PAUSED: return wire::state::paused;
            case MC_PLAYBACK_PREPARED: return wire::state::prepared;
            default: return wire::state::stopped;
        }
    }

    static json repeatModeToJson(mc_playback_repeat_mode repeat) {
        switch (repeat) {
            case MC_PLAYBACK_REPEAT_TRACK: return wire::repeat::track;
            case MC_PLAYBACK_REPEAT_LIST: return wire::repeat::list;
            default: return wire::repeat::none;
        }
    }

    json playbackOverviewToJson(const mc_playback_state& playbackState, const mc_play_queue* queue,
        bool queueUsesServerLibrary)
    {
        const auto count = mc_play_queue_get_count(queue);
        const auto current = mc_play_queue_get_current_index(queue);
        const auto retained = mc_play_queue_get_retained_index(queue);
        return {
            { wire::field::current_queue_index, retained < count ? static_cast<int64_t>(retained) : -1 },
            { wire::field::stream_state, playbackState.stream },
            { wire::field::has_replay_gain, playbackState.has_replay_gain },
            { wire::field::queue_version, mc_play_queue_get_revision(queue) },
            { wire::field::queue_uses_server_library, queueUsesServerLibrary },
            { wire::field::playback_state, playbackStateToJson(playbackState.transport_state) },
            { wire::field::repeat_mode, repeatModeToJson(playbackState.repeat) },
            { wire::field::volume, playbackState.volume },
            { wire::field::shuffled, playbackState.shuffled },
            { wire::field::muted, playbackState.muted },
            { wire::field::track_count, count },
            { wire::field::play_queue_position, current < count ? static_cast<int64_t>(current) : -1 },
            { wire::field::playing_duration, playbackState.duration },
            { wire::field::playing_current_time, playbackState.position },
        };
    }

    json playingTrackToJson(const mc_track_page* page, int64_t serverId) {
        auto metadata = trackToJson(page, 0, serverId > 0, true);
        /* older clients use a fixed set of display keys. preserve any extra
        fields the SDK supplies, such as disc number and duration. */
        for (size_t i = 0; i < mc_track_page_get_field_count(page); ++i) {
            const auto field = mc_track_page_get_field_name(page, i);
            const std::string name(field.data, field.length);
            if (name != MC_TRACK_FIELD_TRACK && !metadata.contains(name) &&
                (serverId > 0 || wire::IsDisplayField(name)))
            {
                const auto value = mc_track_page_get_string(page, 0, i);
                if (value.data) {
                    metadata[name] = std::string(value.data, value.length);
                }
            }
        }
        metadata[wire::field::id] = serverId;
        return metadata;
    }

    json albumToJson(const json& album) {
        const auto& metadata = album.at("metadata");
        const auto integer = [&](const char* name) -> int64_t {
            const auto value = metadata.value(name, std::string());
            return value.empty() ? int64_t { 0 } : std::stoll(value);
        };
        return {
            { wire::field::title, album.at("value") },
            { wire::field::id, album.at("id") },
            { wire::field::thumbnail_id, integer("thumbnail_id") },
            { wire::field::album_artist_id, integer("album_artist_id") },
            { wire::field::album_artist, metadata.value("album_artist", "") },
        };
    }

    bool validFields(const json& options) {
        const auto& fields = options.at(wire::field::fields);
        return fields.is_array() && fields.size() <= MC_TRACK_QUERY_MAX_FIELDS &&
            std::all_of(fields.begin(), fields.end(), [](const json& field) {
                return field.is_string() && field.get_ref<const std::string&>().find('\0') == std::string::npos;
            });
    }

    std::vector<const char*> requestedFields(const json& options) {
        std::vector<const char*> names;
        if (options.contains(wire::field::fields)) {
            for (const auto& name : options.at(wire::field::fields)) {
                names.push_back(name.get_ref<const std::string&>().c_str());
            }
        }
        return names;
    }

    json pageToJson(const mc_track_page* page, bool serverIds) {
        auto fields = json::array();
        std::vector<bool> visible;
        for (size_t i = 0; i < mc_track_page_get_field_count(page); ++i) {
            const auto field = mc_track_page_get_field_name(page, i);
            const std::string name(field.data, field.length);
            fields.push_back(name);
            visible.push_back(serverIds || wire::IsDisplayField(name));
        }

        auto rows = json::array();
        for (size_t i = 0; i < mc_track_page_get_count(page); ++i) {
            auto values = json::array();
            for (size_t j = 0; j < visible.size(); ++j) {
                auto field = json::array();
                if (visible[j]) {
                    for (size_t k = 0; k < mc_track_page_get_value_count(page, i, j); ++k) {
                        const auto value = mc_track_page_get_string_at(page, i, j, k);
                        field.push_back(std::string(value.data, value.length));
                    }
                }
                values.push_back(std::move(field));
            }
            json row = {
                { wire::field::id, serverIds ? mc_track_page_get_id(page, i) : 0 },
                { "values", std::move(values) },
            };
            auto gain = mc_replay_gain_values MC_REPLAY_GAIN_VALUES_DEFAULT;
            if (mc_track_page_get_replay_gain(page, i, &gain) == MC_OK) {
                auto& tags = row["replayGain"];
                tags["explicitPresence"] = true;
                const auto put = [&](const char* name, const mc_replay_gain_value& value) {
                    if (value.present) {
                        tags[name] = value.value;
                    }
                };
                put("albumGain", gain.album_gain);
                put("albumPeak", gain.album_peak);
                put("trackGain", gain.track_gain);
                put("trackPeak", gain.track_peak);
            }
            rows.push_back(std::move(row));
        }
        return {
            { wire::field::total, mc_track_page_get_total(page) },
            { wire::field::fields, std::move(fields) },
            { wire::field::count, rows.size() },
            { wire::field::data, std::move(rows) },
        };
    }

    std::string fieldText(const mc_track_page* page, size_t row, size_t field) {
        const auto value = mc_track_page_get_string(page, row, field);
        return std::string(value.data ? value.data : "", value.length);
    }

    int64_t fieldInteger(const mc_track_page* page, size_t row, size_t field) {
        const auto value = mc_track_page_get_string(page, row, field);
        int64_t result = 0;
        if (value.data) {
            std::from_chars(value.data, value.data + value.length, result);
        }
        return result;
    }

    json trackToJson(const mc_track_page* page, size_t row, bool serverIds, bool matchFields) {
        std::array<size_t, sizeof(TrackFields) / sizeof(TrackFields[0])> indexes {};
        for (size_t i = 0; i < indexes.size(); ++i) {
            indexes[i] = matchFields ? SIZE_MAX : i;
            if (matchFields) {
                for (size_t j = 0; j < mc_track_page_get_field_count(page); ++j) {
                    const auto name = mc_track_page_get_field_name(page, j);
                    if (std::string_view(name.data, name.length) == TrackFields[i]) {
                        indexes[i] = j;
                        break;
                    }
                }
            }
        }
        return {
            { wire::field::id, serverIds ? mc_track_page_get_id(page, row) : 0 },
            { wire::field::external_id, serverIds ? fieldText(page, row, indexes[ExternalId]) : "" },
            { wire::field::title, fieldText(page, row, indexes[Title]) },
            { wire::field::track_num, fieldInteger(page, row, indexes[TrackNumber]) },
            { wire::field::album, fieldText(page, row, indexes[Album]) },
            { wire::field::album_id, serverIds ? fieldInteger(page, row, indexes[AlbumId]) : 0 },
            { wire::field::album_artist, fieldText(page, row, indexes[AlbumArtist]) },
            { wire::field::album_artist_id, serverIds ? fieldInteger(page, row, indexes[AlbumArtistId]) : 0 },
            { wire::field::artist, fieldText(page, row, indexes[Artist]) },
            { wire::field::artist_id, serverIds ? fieldInteger(page, row, indexes[ArtistId]) : 0 },
            { wire::field::genre, fieldText(page, row, indexes[Genre]) },
            { wire::field::genre_id, serverIds ? fieldInteger(page, row, indexes[GenreId]) : 0 },
            { wire::field::thumbnail_id, serverIds ? fieldInteger(page, row, indexes[ThumbnailId]) : 0 },
        };
    }
}
