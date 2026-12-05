#pragma once

#include <musikcore/library.h>
#include <musikcore/plugin/library-operation.h>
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

    inline constexpr mc_string_view TrackFields[] {
        stringView(MC_TRACK_FIELD_EXTERNAL_ID), stringView(MC_TRACK_FIELD_TITLE), stringView(MC_TRACK_FIELD_TRACK),
        stringView(MC_TRACK_FIELD_ALBUM), stringView(MC_TRACK_FIELD_ALBUM_ID), stringView(MC_TRACK_FIELD_ALBUM_ARTIST),
        stringView(MC_TRACK_FIELD_ALBUM_ARTIST_ID), stringView(MC_TRACK_FIELD_ARTIST), stringView(MC_TRACK_FIELD_VISUAL_ARTIST_ID),
        stringView(MC_TRACK_FIELD_GENRE), stringView(MC_TRACK_FIELD_VISUAL_GENRE_ID), stringView(MC_TRACK_FIELD_THUMBNAIL_ID),
    };

    nlohmann::json playbackOverviewToJson(const mc_playback_snapshot& snapshot, const mc_play_queue* queue,
        bool queueUsesServerLibrary);

    nlohmann::json playingTrackToJson(const mc_track_page* page, int64_t serverId);

    nlohmann::json trackSearchToJson(const mc_track_list* tracks);
    nlohmann::json libraryTrackPageToJson(const mc_track_page* page, bool projected);

    nlohmann::json categoryFieldsToJson(const mc_library_category_fields& fields, bool raw);
    nlohmann::json categoryPageToJson(const mc_library_category_page& page, bool raw, bool paged);
    nlohmann::json albumListToJson(const mc_library_album_list& albums, bool raw, bool paged);

    bool validFields(const nlohmann::json& options);
    std::vector<mc_string_view> requestedFields(const nlohmann::json& options);

    /* serialize the requested display columns, preserving each tag's separate values. */
    nlohmann::json pageToJson(const mc_track_page* page, bool serverIds);

    std::string fieldText(const mc_track_page* page, size_t row, size_t field);
    nlohmann::json trackToJson(const mc_track_page* page, size_t row, bool matchFields = false);
}
