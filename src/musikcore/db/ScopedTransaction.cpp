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

#include "pch.hpp"

#include <musikcore/db/ScopedTransaction.h>
#include <musikcore/db/Connection.h>
#include <musikcore/common/Contract.h>
#include <sqlite/sqlite3.h>
#include <stdexcept>

using namespace musik::core::db;

ScopedTransaction::ScopedTransaction(Connection& connection)
: connection(&connection) {
    if (connection.Execute("BEGIN IMMEDIATE TRANSACTION") != Okay) {
        throw std::runtime_error("could not begin SQLite write transaction");
    }
}

ScopedTransaction::~ScopedTransaction() {
    /* SQLite can roll back automatically on a write failure. if the transaction
    is still open, release the writer before reusing the connection. */
    if (this->connection && !sqlite3_get_autocommit(this->connection->NativeHandle())) {
        musik::contract::Assert(
            this->connection->Execute("ROLLBACK TRANSACTION") == Okay, "could not roll back SQLite transaction");
    }
}

bool ScopedTransaction::Commit() {
    musik::contract::Assert(this->connection != nullptr, "SQLite transaction already committed");
    if (this->connection->Execute("COMMIT TRANSACTION") != Okay) {
        return false;
    }
    this->connection = nullptr;
    return true;
}
