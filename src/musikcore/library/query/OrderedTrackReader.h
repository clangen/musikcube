#pragma once

#include "TrackReadBackend.h"

namespace musik { namespace core { namespace library {
    class LocalLibraryBackend;

    namespace query {
        std::shared_ptr<const TrackReadBackend> OpenOrderedTrackReader(
            const std::shared_ptr<LocalLibraryBackend>& library);
    }
} } }
