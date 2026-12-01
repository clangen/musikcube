#pragma once

#include "TrackReadQueries.h"
#include <atomic>
#include <memory>
#include <mutex>

struct sqlite3;

namespace musik { namespace core { namespace library { namespace query {
    /* serializes access to a reusable read-only SQLite connection. */
    class SqliteTrackReader final {
    public:
        explicit SqliteTrackReader(std::string path);
        bool Run(const TrackSearchQuery& query, std::shared_ptr<const TrackListData>& rows, std::shared_ptr<const Library> origin, const std::atomic_bool& canceled) const;
        bool Run(const TrackPageQuery& query, ProjectedTrackPage& page, const std::atomic_bool& canceled) const;

    private:
        template<class Query, class Result, class... Args>
        bool Read(const Query& query, Result& result, const std::atomic_bool& canceled, Args&&... args) const;
        bool Open(const std::atomic_bool& canceled) const;

        const std::string path;
        mutable std::mutex mutex;
        mutable std::unique_ptr<sqlite3, int (*)(sqlite3*)> database;
    };
} } } }
