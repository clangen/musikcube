#include "SqliteTrackReader.h"
#include <musikcore/db/ScopedQueryCancellation.h>

#include <musikcore/db/SqliteExtensions.h>
#include <sqlite3.h>
#include <mutex>

namespace musik { namespace core { namespace library { namespace query {
    SqliteTrackReader::SqliteTrackReader(std::string path)
    : path(std::move(path))
    , database(nullptr, sqlite3_close) {}

    bool SqliteTrackReader::Run(const TrackSearchQuery& query, TrackSearchRows& rows,
        const std::atomic_bool& canceled) const
    {
        return this->Read(query, rows, canceled);
    }

    bool SqliteTrackReader::Run(const TrackPageQuery& query, ProjectedTrackPage& page,
        const std::atomic_bool& canceled) const
    {
        return this->Read(query, page, canceled);
    }

    template<class Query, class Result>
    bool SqliteTrackReader::Read(const Query& query, Result& result, const std::atomic_bool& canceled) const {
        std::lock_guard<std::mutex> lock(this->mutex);
        if (canceled.load() || (!this->database && !this->Open(canceled))) {
            return false;
        }
        db::ScopedQueryCancellation control { this->database.get(), canceled };
        return query.Run(this->database.get(), result);
    }

    bool SqliteTrackReader::Open(const std::atomic_bool& canceled) const {
        sqlite3* raw = nullptr;
        const int opened = sqlite3_open_v2(this->path.c_str(), &raw, SQLITE_OPEN_READONLY | SQLITE_OPEN_PRIVATECACHE, nullptr);
        decltype(this->database) database(raw, sqlite3_close);
        if (opened != SQLITE_OK) {
            return false;
        }
        db::ScopedQueryCancellation control { database.get(), canceled };
        /* keep metadata pages warm without retaining the full search working set. */
        if (sqlite3_exec(database.get(), "PRAGMA cache_size=-256", nullptr, nullptr, nullptr) != SQLITE_OK ||
            db::SqliteExtensions::Register(database.get()) != SQLITE_OK)
        {
            return false;
        }
        this->database = std::move(database);
        return true;
    }
} } } }
