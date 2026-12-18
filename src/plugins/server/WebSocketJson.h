#pragma once

#include <musikcore/library.h>
#include <musikcore/playback.h>
#include <nlohmann/json.hpp>
#include <memory>
#include <string_view>
#include <vector>

namespace websocket_json {
    struct ReleasePage {
        void operator()(mc_track_page* page) const { mc_track_page_destroy(&page); }
    };

    using Page = std::unique_ptr<mc_track_page, ReleasePage>;

    constexpr mc_string_view stringView(std::string_view name) { return { name.data(), name.size() }; }

    enum TrackField : size_t {
        ExternalId, Title, TrackNumber, Album, AlbumId, AlbumArtist, AlbumArtistId,
        Artist, ArtistId, Genre, GenreId, ThumbnailId
    };

    inline constexpr const char* TrackFields[] {
        MC_TRACK_FIELD_EXTERNAL_ID, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_TRACK,
        MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_ALBUM_ID, MC_TRACK_FIELD_ALBUM_ARTIST,
        MC_TRACK_FIELD_ALBUM_ARTIST_ID, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_VISUAL_ARTIST_ID,
        MC_TRACK_FIELD_GENRE, MC_TRACK_FIELD_VISUAL_GENRE_ID, MC_TRACK_FIELD_THUMBNAIL_ID,
    };

    nlohmann::json playbackOverviewToJson(const mc_playback_state& playbackState, const mc_play_queue* queue,
        bool queueUsesServerLibrary);

    nlohmann::json playingTrackToJson(const mc_track_page* page, int64_t serverId);

    nlohmann::json albumToJson(const nlohmann::json& album);

    bool validFields(const nlohmann::json& options);
    std::vector<const char*> requestedFields(const nlohmann::json& options);

    /* serialize the requested display columns, preserving each tag's separate values. */
    nlohmann::json pageToJson(const mc_track_page* page, bool serverIds);

    std::string fieldText(const mc_track_page* page, size_t row, size_t field);
    nlohmann::json trackToJson(
        const mc_track_page* page, size_t row, bool serverIds = true, bool matchFields = false);
}
