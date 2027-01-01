//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include <musikcore/db/Connection.h>
#include <musikcore/db/SqliteExtensions.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <sqlite/sqlite3.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using namespace musik::core::db;

Connection::Connection() noexcept
: connection(nullptr) {
}

Connection::~Connection() {
    this->Close();
}

int Connection::Open(const std::string& database, unsigned int options, unsigned int cache) {
    const bool readOnly = (options & ReadOnly) != 0;
    int flags = readOnly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
    if (!readOnly && !(options & NoCreate)) {
        flags |= SQLITE_OPEN_CREATE;
    }
    const int result = sqlite3_open_v2(database.c_str(), &this->connection, flags | SQLITE_OPEN_PRIVATECACHE, nullptr);
    if (result != SQLITE_OK) {
        return result;
    }
    /* even connection-local pragmas can need a read lock. */
    sqlite3_busy_timeout(this->connection, options & NoWait ? 0 : DefaultBusyTimeoutMs);
    if (SqliteExtensions::Register(this->connection) != SQLITE_OK) {
        this->Close();
        return Error;
    }
    if (readOnly) {
        return Okay;
    }

    /* opening a connection must not reconfigure the database on disk. */
    const auto initialized = sqlite3_exec(this->connection,
        "PRAGMA synchronous=NORMAL; PRAGMA count_changes=0; PRAGMA temp_store=MEMORY;",
        nullptr, nullptr, nullptr);
    if (initialized != SQLITE_OK || !cache) {
        return initialized;
    }
    /* convert KiB to 4 KiB pages. */
    const auto cacheSize = "PRAGMA cache_size=" + std::to_string(cache / 4);
    return sqlite3_exec(this->connection, cacheSize.c_str(), nullptr, nullptr, nullptr);
}

int Connection::Close() noexcept {
    if (sqlite3_close(this->connection) == SQLITE_OK) {
        this->connection = 0;
        return Okay;
    }

    return Error;
}

int Connection::Execute(const char* sql) {
    sqlite3_stmt* stmt = nullptr;

    if (this->PrepareStatement(sql, &stmt) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return Error;
    }

    const int error = this->StepStatement(stmt);
    if (error != SQLITE_OK && error != SQLITE_DONE) {
        sqlite3_finalize(stmt);
        return Error;
    }

    sqlite3_reset(stmt);
    sqlite3_finalize(stmt);

    return Okay;
}

void Connection::Checkpoint() noexcept {
    sqlite3_wal_checkpoint(this->connection, nullptr);
}

int64_t Connection::LastInsertedId() noexcept {
    return sqlite3_last_insert_rowid(this->connection);
}

int Connection::LastModifiedRowCount() noexcept {
    return narrow_cast<int>(sqlite3_changes(this->connection));
}

bool Connection::IsBusy() const noexcept {
    const auto code = sqlite3_errcode(this->connection);
    return code == SQLITE_BUSY || code == SQLITE_LOCKED;
}

void Connection::Interrupt() {
    std::unique_lock<std::mutex> lock(this->mutex);
    sqlite3_interrupt(this->connection);
}

int Connection::PrepareStatement(const char* sql, sqlite3_stmt** stmt) {
    std::unique_lock<std::mutex> lock(this->mutex);
    const int result = sqlite3_prepare_v2(this->connection, sql, -1, stmt, nullptr);
    return this->RecordResult(result);
}

int Connection::StepStatement(sqlite3_stmt *stmt) noexcept {
    const int result = sqlite3_step(stmt);
    return this->RecordResult(result);
}

int Connection::RecordResult(int result) noexcept {
    if (result != SQLITE_OK && result != SQLITE_ROW && result != SQLITE_DONE) {
        this->errors.fetch_add(1, std::memory_order_relaxed);
    }
    return result;
}
