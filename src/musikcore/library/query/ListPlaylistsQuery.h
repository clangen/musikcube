#pragma once

#include "ScopeWire.h"
#include "util/SourcePredicate.h"
#include <musikcore/common/LibraryQueryJson.h>
#include <musikcore/db/Statement.h>
#include <musikcore/library.h>
#include <musikcore/library/QueryBase.h>

namespace musik { namespace core { namespace library { namespace query {

    class ListPlaylistsQuery final : public QueryBase {
    public:
        struct Entry {
            int64_t id;
            std::string name;
            std::optional<int32_t> sourceId;
            mc_playlist_kind kind;
        };

        inline static const std::string kQueryName = "ListPlaylistsQuery";

        std::string Name() override { return kQueryName; }
        const std::vector<Entry>& GetResult() const { return this->entries; }

        std::string SerializeQuery() override {
            return nlohmann::json {
                { "name", kQueryName }, { "options", { { "scope", EncodeScope(this->scope) } } }
            }.dump();
        }

        static std::shared_ptr<ListPlaylistsQuery> DeserializeQuery(const nlohmann::json& request) {
            const auto& options = request.at("options");
            if (request.at("name") != kQueryName || !options.contains("scope")) {
                throw std::invalid_argument("invalid playlist listing");
            }
            auto query = std::make_shared<ListPlaylistsQuery>();
            query->SetScope(DecodeScope(options));
            return query;
        }

        std::string SerializeResult() override {
            auto rows = nlohmann::json::array();
            for (const auto& entry : this->entries) {
                rows.push_back({
                    { "id", entry.id }, { "name", entry.name }, { "kind", entry.kind },
                    { "source_id", entry.sourceId ? nlohmann::json(*entry.sourceId) : nlohmann::json(nullptr) },
                });
            }
            return nlohmann::json { { "result", std::move(rows) } }.dump();
        }

        void DeserializeResult(const std::string& data) override {
            this->SetStatus(db::IQuery::Failed);
            const auto response = ParseLibraryQueryJson(data);
            const auto& result = response.at("result").get_ref<const nlohmann::json::array_t&>();
            std::vector<Entry> rows;
            rows.reserve(result.size());
            for (const auto& row : result) {
                const auto& id = row.at("id");
                const auto& kind = row.at("kind");
                const auto& source = row.at("source_id");
                if (!id.is_number_integer() || id.get<int64_t>() <= 0 ||
                    !kind.is_number_integer() || (kind != MC_PLAYLIST_MANUAL && kind != MC_PLAYLIST_SMART))
                {
                    throw std::invalid_argument("invalid playlist ID or kind");
                }
                std::optional<int32_t> owner;
                if (!source.is_null()) {
                    if (!source.is_number_integer() || source.get<int64_t>() < 0 || source.get<int64_t>() > INT32_MAX) {
                        throw std::invalid_argument("invalid playlist source");
                    }
                    owner = source.get<int32_t>();
                }
                rows.push_back({ id.get<int64_t>(), row.at("name").get<std::string>(), owner, kind.get<mc_playlist_kind>() });
            }
            this->entries = std::move(rows);
            this->SetStatus(db::IQuery::Finished);
        }

    protected:
        bool OnRun(db::Connection& database) override {
            // List each playlist once without loading its saved rules or evaluating membership.
            category::ArgumentList args;
            std::string sql =
                "SELECT p.id,p.name,p.source_id,s.playlist_id FROM playlists p "
                "LEFT JOIN smart_playlists s ON s.playlist_id=p.id WHERE 1";
            sql += category::SourcePredicate(this->scope, "p.source_id", args, true);
            sql += " ORDER BY p.name,p.id";

            db::Statement statement(sql.c_str(), database);
            category::Apply(statement, args);
            this->entries.clear();
            int status;
            while ((status = statement.Step()) == db::Row) {
                this->entries.push_back({
                    statement.ColumnInt64(0), statement.ColumnText(1),
                    statement.IsNull(2) ? std::nullopt : std::optional<int32_t>(statement.ColumnInt32(2)),
                    statement.IsNull(3) ? MC_PLAYLIST_MANUAL : MC_PLAYLIST_SMART,
                });
            }
            return status == db::Done;
        }

    private:
        std::vector<Entry> entries;
    };
} } } }
