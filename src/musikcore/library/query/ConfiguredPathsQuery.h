#pragma once

#include <musikcore/library/QueryBase.h>
#include <musikcore/db/Statement.h>

namespace musik { namespace core { namespace library { namespace query {

    /* reads library configuration without constructing an indexer. use for a
    library-only runtime; QueryBase owns synchronization and is not copyable. */
    class ConfiguredPathsQuery final : public QueryBase {
        public:
            std::string Name() override { return "ConfiguredPaths"; }
            bool GetResult() const { return this->configured; }

        private:
            bool OnRun(db::Connection& db) override {
                db::Statement statement("SELECT 1 FROM paths LIMIT 1", db);
                const auto result = statement.Step();
                this->configured = result == db::Row;
                return result == db::Row || result == db::Done;
            }

            bool configured = false;
    };

} } } }
