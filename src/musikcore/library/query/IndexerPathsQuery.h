#pragma once

#include <musikcore/library/QueryBase.h>
#include <musikcore/db/Statement.h>
#include <algorithm>
#include <string>
#include <vector>

namespace musik { namespace core { namespace library { namespace query {

    class IndexerPathsQuery final : public QueryBase {
    public:
        std::string Name() override { return "IndexerPaths"; }
        const auto& GetResult() const { return this->paths; }

    private:
        bool OnRun(db::Connection& db) override {
            this->paths.clear();
            db::Statement read("SELECT id, path FROM paths ORDER BY id", db);
            int result;
            while ((result = read.Step()) == db::Row) {
                this->paths.emplace_back(read.ColumnInt64(0), read.ColumnText(1));
            }
            return result == db::Done;
        }

        std::vector<std::pair<int64_t, std::string>> paths;
    };

    /* the edit transaction only changes roots. keep the IDs of retained paths. */
    class SaveIndexerPathsQuery final : public QueryBase {
    public:
        using Paths = std::vector<std::string>;

        SaveIndexerPathsQuery(const Paths& before, const Paths& after)
        : before(before), after(after) {}

        std::string Name() override { return "SaveIndexerPaths"; }

    private:
        bool OnRun(db::Connection& db) override {
            for (const auto& path : this->before) {
                if (std::ranges::find(this->after, path) == this->after.end()) {
                    db::Statement remove("DELETE FROM paths WHERE path=?", db);
                    remove.BindText(0, path);
                    if (remove.Step() != db::Done) {
                        return false;
                    }
                }
            }
            for (const auto& path : this->after) {
                if (std::ranges::find(this->before, path) == this->before.end()) {
                    db::Statement add("INSERT INTO paths(path) VALUES(?)", db);
                    add.BindText(0, path);
                    if (add.Step() != db::Done) {
                        return false;
                    }
                }
            }
            return true;
        }

        const Paths& before;
        const Paths& after;
    };

    class ReconcileIndexerPathsQuery final : public QueryBase {
    public:
        std::string Name() override { return "ReconcileIndexerPaths"; }

    private:
        bool OnRun(db::Connection& db) override {
            /* a cancelled removal or a change to a parent directory can leave
            unchanged tracks pointing at an old ID. match the longest current
            root, including its trailing separator, before deleting leftovers. */
            db::ScopedTransaction transaction(db);
            return db.Execute(
                "UPDATE tracks SET path_id=coalesce(("
                " SELECT id FROM paths WHERE substr(tracks.filename,1,length(path))=path"
                " ORDER BY length(path) DESC LIMIT 1),path_id)"
                " WHERE source_id=0 AND path_id NOT IN (SELECT id FROM paths)") == db::Okay &&
                db.Execute("DELETE FROM tracks WHERE source_id=0 AND path_id NOT IN (SELECT id FROM paths)") == db::Okay &&
                transaction.Commit();
        }
    };

} } } }
