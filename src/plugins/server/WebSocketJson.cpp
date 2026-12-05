#include <musikcore/net/ServerWebSocketProtocol.h>
#include "WebSocketJson.h"

#include <algorithm>
#include <array>
#include <charconv>

using nlohmann::json;

namespace wire = musik::core::net::server_websocket;

namespace websocket_json {
    static json playbackStateToJson(mc_playback_state state) {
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

    json playbackOverviewToJson(const mc_playback_snapshot& snapshot, const mc_play_queue* queue,
        bool queueUsesServerLibrary)
    {
        const auto count = mc_play_queue_get_count(queue);
        const auto current = mc_play_queue_get_current_index(queue);
        const auto retained = mc_play_queue_get_retained_index(queue);
        return {
            { wire::field::current_queue_index, retained < count ? static_cast<int64_t>(retained) : -1 },
            { wire::field::stream_state, snapshot.stream },
            { wire::field::has_replay_gain, snapshot.has_replay_gain },
            { wire::field::queue_version, mc_play_queue_get_revision(queue) },
            { wire::field::queue_uses_server_library, queueUsesServerLibrary },
            { wire::field::playback_state, playbackStateToJson(snapshot.state) },
            { wire::field::repeat_mode, repeatModeToJson(snapshot.repeat) },
            { wire::field::volume, snapshot.volume },
            { wire::field::shuffled, snapshot.shuffled },
            { wire::field::muted, snapshot.muted },
            { wire::field::track_count, count },
            { wire::field::play_queue_position, current < count ? static_cast<int64_t>(current) : -1 },
            { wire::field::playing_duration, snapshot.duration },
            { wire::field::playing_current_time, snapshot.position },
        };
    }

    json playingTrackToJson(const mc_track_page* page, int64_t serverId) {
        auto metadata = trackToJson(page, 0, true);
        /* older clients use a fixed set of display keys. preserve any extra
        fields the SDK supplies, such as disc number and duration. */
        for (size_t i = 0; i < mc_track_page_get_field_count(page); ++i) {
            const auto field = mc_track_page_get_field_name(page, i);
            const std::string name(field.data, field.length);
            if (name != MC_TRACK_FIELD_TRACK && !metadata.contains(name)) {
                const auto value = mc_track_page_get_string(page, 0, i);
                if (value.data) {
                    metadata[name] = std::string(value.data, value.length);
                }
            }
        }
        metadata[wire::field::id] = serverId;
        return metadata;
    }

    static std::string string(mc_string_view value) {
        return std::string(value.data ? value.data : "", value.length);
    }

    json categoryFieldsToJson(const mc_library_category_fields& fields, bool raw) {
        json rows = raw ? json() : json::array();
        for (size_t i = 0; i < fields.count; ++i) {
            if (raw) {
                rows.push_back({ { "id", 0 }, { "value", string(fields.fields[i]) },
                    { "type", "category" }, { "source_id", nullptr } });
            }
            else {
                rows.push_back(string(fields.fields[i]));
            }
        }
        return json { { raw ? "result" : wire::field::data, std::move(rows) } };
    }

    json categoryPageToJson(const mc_library_category_page& page, bool raw, bool paged) {
        json rows = raw ? json() : json::array();
        for (size_t i = 0; i < page.count; ++i) {
            const auto& entry = page.entries[i];
            json row { { "id", entry.key }, { "value", string(entry.value) } };
            if (raw) {
                row["type"] = string(entry.type);
                row["source_id"] = entry.source_id >= 0 ? json(entry.source_id) : json();
            }
            rows.push_back(std::move(row));
        }
        json output { { raw ? "result" : wire::field::data, std::move(rows) } };
        if (paged) {
            output[wire::field::total] = page.total;
            output[raw ? "anchorIndex" : wire::field::anchor_index] =
                page.anchor_index == SIZE_MAX ? -1 : static_cast<int64_t>(page.anchor_index);
        }
        return output;
    }

    json albumListToJson(const mc_library_album_list& albums, bool raw, bool paged) {
        json rows = raw && !paged ? json() : json::array();
        for (size_t i = 0; i < albums.count; ++i) {
            const auto& entry = albums.entries[i];
            if (raw) {
                rows.push_back({
                    { "id", entry.id },
                    { "value", string(entry.title) },
                    { "type", "album" },
                    { "metadata", {
                        { "album_id", std::to_string(entry.id) },
                        { "album", string(entry.title) },
                        { "album_artist_id", std::to_string(entry.artist_id) },
                        { "album_artist", string(entry.artist) },
                        { "thumbnail_id", std::to_string(entry.thumbnail_id) },
                    } },
                });
            }
            else {
                rows.push_back({
                    { wire::field::title, string(entry.title) },
                    { wire::field::id, entry.id },
                    { wire::field::thumbnail_id, entry.thumbnail_id },
                    { wire::field::album_artist_id, entry.artist_id },
                    { wire::field::album_artist, string(entry.artist) },
                });
            }
        }
        json output { { raw ? "result" : wire::field::data, std::move(rows) } };
        if (paged) {
            output[wire::field::total] = albums.total;
        }
        return output;
    }

    bool validFields(const json& options) {
        const auto& fields = options.at(wire::field::fields);
        return fields.is_array() && fields.size() <= MC_TRACK_QUERY_MAX_FIELDS &&
            std::all_of(fields.begin(), fields.end(), [](const json& field) { return field.is_string(); });
    }

    std::vector<mc_string_view> requestedFields(const json& options) {
        std::vector<mc_string_view> names;
        if (options.contains(wire::field::fields)) {
            for (const auto& name : options.at(wire::field::fields)) {
                names.push_back(stringView(name.get_ref<const std::string&>()));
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

    json trackSearchToJson(const mc_track_list* tracks) {
        json ids = json::array(), headers = json::array(), durations, playlistIds = json::array();
        for (size_t i = 0; i < mc_track_list_get_count(tracks); ++i) {
            ids.push_back(mc_track_list_get_id(tracks, i));
            const auto playlistId = mc_track_list_get_playlist_track_id(tracks, i);
            if (playlistId > 0) {
                playlistIds.push_back(playlistId);
            }
            if (mc_track_list_starts_album(tracks, i)) {
                headers.push_back(i);
                durations[std::to_string(i)] = mc_track_list_get_album_duration(tracks, i);
            }
        }
        return {
            { "result", {
                { "trackList", std::move(ids) },
                { "headers", std::move(headers) },
                { "durations", std::move(durations) },
                { "playlistTrackIds", std::move(playlistIds) },
            } },
        };
    }

    json libraryTrackPageToJson(const mc_track_page* page, bool projected) {
        auto encoded = pageToJson(page, true);
        if (projected) {
            return { { "projectedPage", {
                { "fields", std::move(encoded.at(wire::field::fields)) },
                { "rows", std::move(encoded.at(wire::field::data)) },
                { "total", encoded.at(wire::field::total) },
            } } };
        }
        json rows;
        const auto& fields = encoded.at(wire::field::fields);
        for (auto& row : encoded.at(wire::field::data)) {
            const auto id = row.at("id").get<int64_t>();
            json output = {
                { "id", id },
                { "replayGain", row.value("replayGain", json { { "explicitPresence", true } }) },
            };
            auto& values = row.at("values");
            for (size_t i = 0; i < fields.size(); ++i) {
                if (!values[i].empty()) {
                    output[fields[i].get<std::string>()] = std::move(values[i][0]);
                }
            }
            rows[std::to_string(id)] = std::move(output);
        }
        return { { "result", std::move(rows) } };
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

    json trackToJson(const mc_track_page* page, size_t row, bool matchFields) {
        std::array<size_t, sizeof(TrackFields) / sizeof(TrackFields[0])> indexes {};
        for (size_t i = 0; i < indexes.size(); ++i) {
            indexes[i] = matchFields ? SIZE_MAX : i;
            if (matchFields) {
                for (size_t j = 0; j < mc_track_page_get_field_count(page); ++j) {
                    const auto name = mc_track_page_get_field_name(page, j);
                    if (name.length == TrackFields[i].length &&
                        std::string_view(name.data, name.length) ==
                            std::string_view(TrackFields[i].data, TrackFields[i].length))
                    {
                        indexes[i] = j;
                        break;
                    }
                }
            }
        }
        return {
            { wire::field::id, mc_track_page_get_id(page, row) },
            { wire::field::external_id, fieldText(page, row, indexes[ExternalId]) },
            { wire::field::title, fieldText(page, row, indexes[Title]) },
            { wire::field::track_num, fieldInteger(page, row, indexes[TrackNumber]) },
            { wire::field::album, fieldText(page, row, indexes[Album]) },
            { wire::field::album_id, fieldInteger(page, row, indexes[AlbumId]) },
            { wire::field::album_artist, fieldText(page, row, indexes[AlbumArtist]) },
            { wire::field::album_artist_id, fieldInteger(page, row, indexes[AlbumArtistId]) },
            { wire::field::artist, fieldText(page, row, indexes[Artist]) },
            { wire::field::artist_id, fieldInteger(page, row, indexes[ArtistId]) },
            { wire::field::genre, fieldText(page, row, indexes[Genre]) },
            { wire::field::genre_id, fieldInteger(page, row, indexes[GenreId]) },
            { wire::field::thumbnail_id, fieldInteger(page, row, indexes[ThumbnailId]) },
        };
    }
}
