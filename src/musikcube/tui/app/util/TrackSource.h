#pragma once

#include <musikcore/library.hpp>

#include <variant>

namespace musik { namespace cube {
    struct CategoryTracks {
        std::string field;
        int64_t id;
        mc_track_search_order order;

        bool operator==(const CategoryTracks&) const = default;

        mc_request_id Open(musik::core::api::Context& context, const musik::core::api::Library& library,
            musik::core::api::TrackSearchCompletion completion) const
        {
            return library.OpenCategory(context, this->field, this->id, this->order,
                std::move(completion));
        }
    };

    struct PlaylistTracks {
        int64_t id;
        mc_playlist_kind kind;

        bool operator==(const PlaylistTracks&) const = default;

        int64_t SelectionId(const core::api::TrackList& tracks, size_t index) const noexcept {
            /* a regular playlist can contain the same track twice. smart results
            have no stored occurrences, so the track itself identifies the row. */
            return this->kind == MC_PLAYLIST_SMART ? tracks.Id(index) : tracks.PlaylistTrackId(index);
        }

        mc_request_id Open(core::api::Context& context, const core::api::Library& library,
            core::api::TrackSearchCompletion completion) const
        {
            return library.OpenPlaylist(context, this->id, std::move(completion));
        }
    };

    struct DirectoryTracks {
        std::string path;

        bool operator==(const DirectoryTracks&) const = default;

        mc_request_id Open(musik::core::api::Context& context, const musik::core::api::Library& library,
            musik::core::api::TrackSearchCompletion completion) const
        {
            return library.OpenDirectory(context, this->path, std::move(completion));
        }
    };

    using TrackSource = std::variant<CategoryTracks, DirectoryTracks, PlaylistTracks>;
} }
