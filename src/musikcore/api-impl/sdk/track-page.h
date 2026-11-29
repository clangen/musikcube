#pragma once

#include <musikcore/library/query/TrackReadQueries.h>

struct mc_track_page : musik::core::library::query::ProjectedTrackPage {};

#include <musikcore/library.hpp>

namespace musik { namespace core { namespace library { namespace query {
    /* transfer native query rows into the same owned metadata page used by sdk readers. */
    inline api::TrackPage AdoptTrackPage(ProjectedTrackPage page) {
        return api::TrackPage(new mc_track_page { std::move(page) });
    }
} } } }
