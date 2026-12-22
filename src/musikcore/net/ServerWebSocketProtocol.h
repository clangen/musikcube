#pragma once

#include <cstddef>
#include <string_view>

/* wire vocabulary shared by the native client and the server plugin. */
namespace musik { namespace core { namespace net { namespace server_websocket {
    inline constexpr unsigned ApiVersion = 23;
    inline constexpr unsigned MinimumPlaybackApiVersion = 22;
    inline constexpr unsigned ClientSdkVersion = 24;
    inline constexpr std::size_t MaxPageSize = 1000;
    /* Leave room for decimal 64-bit IDs inside a WebSocket frame. */
    inline constexpr std::size_t MaxCommandIds = 100000;

    namespace request {
        inline constexpr char add_queue_tracks[] = "add_queue_tracks";
        inline constexpr char append_to_playlist[] = "append_to_playlist";
        inline constexpr char authenticate[] = "authenticate";
        inline constexpr char clear_library_scope[] = "clear_library_scope";
        inline constexpr char clear_queue[] = "clear_queue";
        inline constexpr char delete_playlist[] = "delete_playlist";
        inline constexpr char get_current_time[] = "get_current_time";
        inline constexpr char get_environment[] = "get_environment";
        inline constexpr char get_equalizer_settings[] = "get_equalizer_settings";
        inline constexpr char get_gain_settings[] = "get_gain_settings";
        inline constexpr char get_library_scope[] = "get_library_scope";
        inline constexpr char get_playback_overview[] = "get_playback_overview";
        inline constexpr char get_transport_type[] = "get_transport_type";
        inline constexpr char invalidate_play_queue_snapshot[] = "invalidate_play_queue_snapshot";
        inline constexpr char list_categories[] = "list_categories";
        inline constexpr char list_output_drivers[] = "list_output_drivers";
        inline constexpr char move_queue_entry[] = "move_queue_entry";
        inline constexpr char next[] = "next";
        inline constexpr char pause[] = "pause";
        inline constexpr char pause_or_resume[] = "pause_or_resume";
        inline constexpr char ping[] = "ping";
        inline constexpr char play_all_tracks[] = "play_all_tracks";
        inline constexpr char play_at_index[] = "play_at_index";
        inline constexpr char play_snapshot_tracks[] = "play_snapshot_tracks";
        inline constexpr char play_tracks[] = "play_tracks";
        inline constexpr char play_tracks_by_category[] = "play_tracks_by_category";
        inline constexpr char previous[] = "previous";
        inline constexpr char query_albums[] = "query_albums";
        inline constexpr char query_category[] = "query_category";
        inline constexpr char query_play_queue_track_ids[] = "query_play_queue_track_ids";
        inline constexpr char query_play_queue_tracks[] = "query_play_queue_tracks";
        inline constexpr char query_tracks[] = "query_tracks";
        inline constexpr char query_tracks_by_category[] = "query_tracks_by_category";
        inline constexpr char query_tracks_by_external_ids[] = "query_tracks_by_external_ids";
        inline constexpr char remove_queue_entry[] = "remove_queue_entry";
        inline constexpr char remove_tracks_from_playlist[] = "remove_tracks_from_playlist";
        inline constexpr char rename_playlist[] = "rename_playlist";
        inline constexpr char replace_queue_tracks[] = "replace_queue_tracks";
        inline constexpr char resume[] = "resume";
        inline constexpr char run_indexer[] = "run_indexer";
        inline constexpr char save_playlist[] = "save_playlist";
        inline constexpr char seek_relative[] = "seek_relative";
        inline constexpr char seek_to[] = "seek_to";
        inline constexpr char send_raw_query[] = "send_raw_query";
        inline constexpr char set_default_output_driver[] = "set_default_output_driver";
        inline constexpr char set_equalizer_settings[] = "set_equalizer_settings";
        inline constexpr char set_gain_settings[] = "set_gain_settings";
        inline constexpr char set_library_scope[] = "set_library_scope";
        inline constexpr char set_transport_type[] = "set_transport_type";
        inline constexpr char set_volume[] = "set_volume";
        inline constexpr char snapshot_play_queue[] = "snapshot_play_queue";
        inline constexpr char stop[] = "stop";
        inline constexpr char toggle_mute[] = "toggle_mute";
        inline constexpr char toggle_repeat[] = "toggle_repeat";
        inline constexpr char toggle_shuffle[] = "toggle_shuffle";
    }

    namespace broadcast {
        inline constexpr char library_changed[] = "library_changed";
        inline constexpr char library_scope_changed[] = "library_scope_changed";
        inline constexpr char play_queue_changed[] = "play_queue_changed";
        inline constexpr char playback_overview_changed[] = "playback_overview_changed";
    }

    namespace field {
        inline constexpr char album[] = "album";
        inline constexpr char album_artist[] = "album_artist";
        inline constexpr char album_artist_id[] = "album_artist_id";
        inline constexpr char album_id[] = "album_id";
        inline constexpr char all[] = "all";
        inline constexpr char anchor_id[] = "anchor_id";
        inline constexpr char anchor_index[] = "anchor_index";
        inline constexpr char api_version[] = "api_version";
        inline constexpr char library_uuid[] = "library_uuid";
        inline constexpr char app_version[] = "app_version";
        inline constexpr char artist[] = "artist";
        inline constexpr char artist_id[] = "artist_id";
        inline constexpr char authenticated[] = "authenticated";
        inline constexpr char bands[] = "bands";
        inline constexpr char category[] = "category";
        inline constexpr char change[] = "change";
        inline constexpr char category_id[] = "category_id";
        inline constexpr char count[] = "count";
        inline constexpr char count_only[] = "count_only";
        inline constexpr char current_queue_index[] = "current_queue_index";
        inline constexpr char data[] = "data";
        inline constexpr char delta[] = "delta";
        inline constexpr char device_id[] = "device_id";
        inline constexpr char device_name[] = "device_name";
        inline constexpr char devices[] = "devices";
        inline constexpr char driver_name[] = "driver_name";
        inline constexpr char duration[] = "duration";
        inline constexpr char enabled[] = "enabled";
        inline constexpr char environment[] = "environment";
        inline constexpr char error[] = "error";
        inline constexpr char error_code[] = "error_code";
        inline constexpr char external_id[] = "external_id";
        inline constexpr char external_ids[] = "external_ids";
        inline constexpr char fields[] = "fields";
        inline constexpr char filename[] = "filename";
        inline constexpr char filter[] = "filter";
        inline constexpr char fraction[] = "fraction";
        inline constexpr char genre[] = "genre";
        inline constexpr char genre_id[] = "genre_id";
        inline constexpr char has_replay_gain[] = "has_replay_gain";
        inline constexpr char id[] = "id";
        inline constexpr char ids[] = "ids";
        inline constexpr char ids_only[] = "ids_only";
        inline constexpr char index[] = "index";
        inline constexpr char limit[] = "limit";
        inline constexpr char muted[] = "muted";
        inline constexpr char name[] = "name";
        inline constexpr char offset[] = "offset";
        inline constexpr char options[] = "options";
        inline constexpr char password[] = "password";
        inline constexpr char play_queue_position[] = "play_queue_position";
        inline constexpr char playback_state[] = "playback_state";
        inline constexpr char playing_current_time[] = "playing_current_time";
        inline constexpr char playing_duration[] = "playing_duration";
        inline constexpr char playing_track[] = "playing_track";
        inline constexpr char playlist_events[] = "playlist_events";
        inline constexpr char playlist_id[] = "playlist_id";
        inline constexpr char playlist_name[] = "playlist_name";
        inline constexpr char position[] = "position";
        inline constexpr char preamp_gain[] = "preamp_gain";
        inline constexpr char predicate_category[] = "predicate_category";
        inline constexpr char predicate_id[] = "predicate_id";
        inline constexpr char predicates[] = "predicates";
        inline constexpr char queue_version[] = "queue_version";
        inline constexpr char queue_uses_server_library[] = "queue_uses_server_library";
        inline constexpr char raw_query_data[] = "raw_query_data";
        inline constexpr char relative[] = "relative";
        inline constexpr char repeat_mode[] = "repeat_mode";
        inline constexpr char replaygain_mode[] = "replaygain_mode";
        inline constexpr char rows[] = "rows";
        inline constexpr char sdk_version[] = "sdk_version";
        inline constexpr char selected[] = "selected";
        inline constexpr char shuffled[] = "shuffled";
        inline constexpr char sort_order[] = "sort_order";
        inline constexpr char sort_orders[] = "sort_orders";
        inline constexpr char stream_state[] = "stream_state";
        inline constexpr char subquery[] = "subquery";
        inline constexpr char success[] = "success";
        inline constexpr char thumbnail_id[] = "thumbnail_id";
        inline constexpr char time[] = "time";
        inline constexpr char title[] = "title";
        inline constexpr char to[] = "to";
        inline constexpr char total[] = "total";
        inline constexpr char track_count[] = "track_count";
        inline constexpr char track_num[] = "track";
        inline constexpr char type[] = "type";
        inline constexpr char value[] = "value";
        inline constexpr char visual_artist_id[] = "visual_artist_id";
        inline constexpr char visual_genre_id[] = "visual_genre_id";
        inline constexpr char volume[] = "volume";
    }

    namespace type {
        inline constexpr char broadcast[] = "broadcast";
        inline constexpr char request[] = "request";
        inline constexpr char response[] = "response";
    }

    namespace value {
        inline constexpr char delta[] = "delta";
        inline constexpr char down[] = "down";
        inline constexpr char invalid[] = "invalid";
        inline constexpr char live[] = "live";
        inline constexpr char playlist[] = "playlist";
        inline constexpr char rebuild[] = "rebuild";
        inline constexpr char reindex[] = "reindex";
        inline constexpr char snapshot[] = "snapshot";
        inline constexpr char unauthenticated[] = "unauthenticated";
        inline constexpr char up[] = "up";
    }

    namespace state {
        inline constexpr char paused[] = "paused";
        inline constexpr char playing[] = "playing";
        inline constexpr char prepared[] = "prepared";
        inline constexpr char stopped[] = "stopped";
    }

    namespace repeat {
        inline constexpr char list[] = "list";
        inline constexpr char none[] = "none";
        inline constexpr char track[] = "track";
    }

    namespace placement {
        inline constexpr char after_current[] = "after_current";
        inline constexpr char end[] = "end";
        inline constexpr char start[] = "start";
    }

    /* Only display tags can cross library boundaries. Never forward arbitrary
       source-specific fields, identifiers, file paths or connection details. */
    inline bool IsDisplayField(std::string_view name) noexcept {
        constexpr std::string_view fields[] = {
            "title", "artist", "album", "album_artist", "genre", "composer", "year", "date",
            "track", "disc", "duration", "bpm", "rating", "lyrics", "last_played", "play_count",
            "date_added", "date_updated",
        };
        for (const auto field : fields) {
            if (field == name) {
                return true;
            }
        }
        return false;
    }
} } } }
