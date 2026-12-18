#include "SqliteTrackReader.h"
#include <musikcore/db/ScopedQueryCancellation.h>

#include <musikcore/db/SqliteExtensions.h>
#include <sqlite3.h>
#include <mutex>
#include <system_error>

namespace musik { namespace core { namespace library { namespace query {
    SqliteTrackReader::SqliteTrackReader(std::string path)
    : path(std::move(path))
    , database(nullptr, sqlite3_close) {}

    /* bind both connections before publishing the writer. later reads must
    never follow a symlink that now points at another library. */
    std::shared_ptr<const SqliteTrackReader> SqliteTrackReader::OpenForWriter(sqlite3* writer) {
        auto reader = std::make_shared<SqliteTrackReader>(sqlite3_db_filename(writer, "main"));
        if (!reader->Open({})) {
            throw std::system_error(std::make_error_code(std::errc::io_error), "Could not open library reader");
        }

        /* on Unix SQLite can detect a rename during open. the Windows VFS
        prevents renames while open and does not implement this file control. */
        int moved = 0;
        const auto status = sqlite3_file_control(writer, "main", SQLITE_FCNTL_HAS_MOVED, &moved);
        if (moved || (status != SQLITE_OK && status != SQLITE_NOTFOUND)) {
            throw std::system_error(std::make_error_code(std::errc::io_error), "Library changed during open");
        }
        return reader;
    }

    bool SqliteTrackReader::Run(const TrackSearchQuery& query, std::shared_ptr<const TrackListData>& rows, std::shared_ptr<const Library> library,
        std::stop_token canceled) const
    {
        return this->Read(query, rows, canceled, std::move(library));
    }

    bool SqliteTrackReader::Run(const TrackPageQuery& query, ProjectedTrackPage& page,
        std::stop_token canceled) const
    {
        return this->Read(query, page, canceled);
    }

    template<class Query, class Result, class... Args>
    bool SqliteTrackReader::Read(const Query& query, Result& result, std::stop_token canceled, Args&&... args) const {
        std::lock_guard<std::mutex> lock(this->mutex);
        if (canceled.stop_requested() || (!this->database && !this->Open(canceled))) {
            return false;
        }
        db::ScopedQueryCancellation control { this->database.get(), canceled };
        return query.Run(this->database.get(), result, std::forward<Args>(args)...);
    }

    bool SqliteTrackReader::Open(std::stop_token canceled) const {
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
