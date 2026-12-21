#include "pch.hpp"
#include "SmartPlaylistQuery.h"
#include "TrackPredicateQuery.h"
#include <musikcore/db/ScopedTransaction.h>
#include <musikcore/db/Statement.h>
#include <musikcore/message.hpp>
#include <musikcore/support/Messages.h>
#include <set>
#include <utf8.h>

namespace musik { namespace core { namespace library { namespace query {
    using Json = nlohmann::json;
    using Operation = SmartPlaylistQuery::Operation;

    const std::string SmartPlaylistQuery::kQueryName = "SmartPlaylistQuery";

    namespace {
        /* a control byte can take six bytes in JSON. allow 1.5 MiB for
        escaped keys and text plus room for the surrounding rule tree. */
        constexpr size_t maxDocumentBytes = 2 * 1024 * 1024;
        constexpr int maxDocumentDepth = 40;

        mc_result validateDefinition(const Json& definition) {
            std::vector<mc_predicate_node> nodes;
            mc_track_predicate_query query = MC_TRACK_PREDICATE_QUERY_DEFAULT;
            return DecodePredicateQuery(definition, nodes, query);
        }

        bool validName(const std::string& name) {
            return !name.empty() && name.find('\0') == std::string::npos && utf8::is_valid(name.begin(), name.end());
        }

        Json encodePlaylist(const SmartPlaylist& playlist) {
            return { { "id", playlist.id }, { "name", playlist.name },
                { "source", playlist.source ? Json(*playlist.source) : Json(nullptr) },
                { "revision", playlist.revision }, { "definition", playlist.definition } };
        }

        int64_t nonnegative(const Json& value) {
            if (!value.is_number_integer() || value.get<int64_t>() < 0) {
                throw std::invalid_argument("expected nonnegative integer");
            }
            return value.get<int64_t>();
        }

        SmartPlaylist decodePlaylist(const Json& value) {
            SmartPlaylist playlist;
            playlist.id = nonnegative(value.at("id"));
            playlist.name = value.at("name").get<std::string>();
            if (!value.at("source").is_null()) {
                const auto source = nonnegative(value.at("source"));
                if (source > INT32_MAX) {
                    throw std::invalid_argument("invalid playlist source");
                }
                playlist.source = (int32_t) source;
            }
            playlist.revision = nonnegative(value.at("revision"));
            playlist.definition = value.at("definition");
            return playlist;
        }
    }

    mc_result ParseStoredPredicateQuery(std::string_view text, Json& definition) {
        if (text.size() > maxDocumentBytes || text.find('\0') != std::string_view::npos) {
            return MC_ERROR_IO;
        }
        try {
            /* a repeated key can replace a restriction or limit. reject it
            before the JSON reader discards the first value. */
            std::vector<std::set<std::string>> keys;
            definition = Json::parse(text, [&](int depth, Json::parse_event_t event, Json& value) {
                if (depth > maxDocumentDepth) {
                    throw std::invalid_argument("stored definition is too deep");
                }
                if (event == Json::parse_event_t::object_start) {
                    keys.emplace_back();
                }
                else if (event == Json::parse_event_t::object_end) {
                    keys.pop_back();
                }
                else if (event == Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second) {
                    throw std::invalid_argument("duplicate smart playlist key");
                }
                return true;
            });
            const auto status = validateDefinition(definition);
            return status == MC_OK || status == MC_ERROR_UNSUPPORTED ? status : MC_ERROR_IO;
        }
        catch (const Json::exception&) {
            return MC_ERROR_IO;
        }
        catch (const std::invalid_argument&) {
            return MC_ERROR_IO;
        }
    }

    SmartPlaylistQuery::SmartPlaylistQuery(LibraryService::Shared service, Operation operation, SmartPlaylist playlist)
    : service(std::move(service))
    , operation(operation)
    , playlist(std::move(playlist)) {
    }

    mc_result SmartPlaylistQuery::Read(db::Connection& connection, SmartPlaylist& result) {
        db::Statement row(
            "SELECT p.name,p.source_id,s.revision,s.definition FROM playlists p "
            "LEFT JOIN smart_playlists s ON s.playlist_id=p.id WHERE p.id=?",
            connection);
        row.BindInt64(0, this->playlist.id);
        const auto step = row.Step();
        if (step != db::Row) {
            return step == db::Done ? MC_ERROR_NOT_FOUND : MC_ERROR_IO;
        }
        if (row.IsNull(2)) {
            return MC_ERROR_UNSUPPORTED;
        }
        result.name = row.ColumnText(0);
        result.source = row.IsNull(1) ? std::nullopt : std::optional<int32_t>(row.ColumnInt32(1));
        result.revision = row.ColumnInt64(2);
        return ParseStoredPredicateQuery(row.ColumnTextView(3), result.definition);
    }

    mc_result SmartPlaylistQuery::Write(db::Connection& connection) {
        if (!validName(this->playlist.name)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto validation = validateDefinition(this->playlist.definition);
        if (validation != MC_OK) {
            return validation;
        }
        const auto document = this->playlist.definition.dump();
        if (document.size() > maxDocumentBytes) {
            return MC_ERROR_REQUEST_TOO_LARGE;
        }

        db::ScopedTransaction transaction(connection);
        if (this->operation == Operation::Create) {
            db::Statement create("INSERT INTO playlists(name,source_id) VALUES(?,?)", connection);
            create.BindText(0, this->playlist.name);
            if (this->playlist.source) {
                create.BindInt32(1, *this->playlist.source);
            }
            else {
                create.BindNull(1);
            }
            if (create.Step() != db::Done) {
                return MC_ERROR_IO;
            }
            this->playlist.id = connection.LastInsertedId();
            db::Statement insert(
                "INSERT INTO smart_playlists(playlist_id,definition,revision) VALUES(?,?,1)", connection);
            insert.BindInt64(0, this->playlist.id);
            insert.BindText(1, document);
            if (insert.Step() != db::Done) {
                return MC_ERROR_IO;
            }
        }
        else {
            /* read the existing revision inside the write transaction. a stale
            editor cannot overwrite another editor or a newer definition format. */
            const auto expected = this->playlist.revision;
            SmartPlaylist current;
            const auto status = this->Read(connection, current);
            if (status != MC_OK) {
                return status;
            }
            if (current.revision != expected || expected >= INT64_MAX) {
                return MC_ERROR_STALE_SNAPSHOT;
            }
            db::Statement metadata("UPDATE playlists SET name=?,source_id=? WHERE id=?", connection);
            metadata.BindText(0, this->playlist.name);
            if (this->playlist.source) {
                metadata.BindInt32(1, *this->playlist.source);
            }
            else {
                metadata.BindNull(1);
            }
            metadata.BindInt64(2, this->playlist.id);
            if (metadata.Step() != db::Done || connection.LastModifiedRowCount() != 1) {
                return MC_ERROR_IO;
            }
            db::Statement update(
                "UPDATE smart_playlists SET definition=?,revision=revision+1 WHERE playlist_id=?", connection);
            update.BindText(0, document);
            update.BindInt64(1, this->playlist.id);
            if (update.Step() != db::Done || connection.LastModifiedRowCount() != 1) {
                return MC_ERROR_IO;
            }
        }
        return transaction.Commit() ? MC_OK : MC_ERROR_IO;
    }

    void SmartPlaylistQuery::Notify() {
        if (this->resultCode == MC_OK && (this->operation == Operation::Create || this->operation == Operation::Update)) {
            const auto event =
                this->operation == Operation::Create ? message::PlaylistCreated : message::PlaylistModified;
            this->service->Broadcast(runtime::Message::Create(nullptr, event, this->playlist.id));
        }
    }

    bool SmartPlaylistQuery::OnRun(db::Connection& connection) {
        switch (this->operation) {
            case Operation::Schema:
                this->resultCode = DescribePredicateQuery(connection, this->scope, this->playlist.definition);
                break;
            case Operation::Select:
                this->resultCode =
                    EvaluatePredicateQuery(connection, this->playlist.definition, this->scope, -1, 0, this->result);
                break;
            case Operation::Read:
                this->resultCode = this->Read(connection, this->playlist);
                break;
            case Operation::Create:
            case Operation::Update:
                this->resultCode = this->Write(connection);
                this->Notify();
                break;
        }
        /* a processed refusal has a known outcome, even on a remote writer. */
        return true;
    }

    std::string SmartPlaylistQuery::SerializeQuery() {
        return Json {
            { "name", kQueryName },
            { "options",
                { { "operation", this->operation }, { "scope", EncodeScope(this->scope) },
                    { "playlist", encodePlaylist(this->playlist) } } }
        }.dump();
    }

    std::shared_ptr<SmartPlaylistQuery> SmartPlaylistQuery::DeserializeQuery(
        LibraryService::Shared service, const Json& request) {
        const auto& options = request.at("options");
        const auto op = nonnegative(options.at("operation"));
        if (op > (int) Operation::Update || !options.contains("scope")) {
            throw std::invalid_argument("invalid smart playlist query");
        }
        const auto operation = (Operation) op;
        auto playlist = decodePlaylist(options.at("playlist"));
        if (((operation == Operation::Read || operation == Operation::Update) && playlist.id == 0) ||
            (operation == Operation::Update && !playlist.revision))
        {
            throw std::invalid_argument("invalid smart playlist target");
        }
        auto command = std::make_shared<SmartPlaylistQuery>(std::move(service), operation, std::move(playlist));
        command->SetScope(DecodeScope(options));
        return command;
    }

    std::string SmartPlaylistQuery::SerializeResult() {
        Json reply = { { "status", this->resultCode } };
        if (this->resultCode == MC_OK) {
            switch (this->operation) {
                case Operation::Schema:
                    reply["schema"] = this->playlist.definition;
                    break;
                case Operation::Select:
                    reply["tracks"] = this->EncodeResult().at("result");
                    break;
                case Operation::Read:
                    reply["playlist"] = encodePlaylist(this->playlist);
                    break;
                case Operation::Create:
                case Operation::Update:
                    reply["id"] = this->playlist.id;
                    break;
            }
        }
        return Json { { "result", std::move(reply) } }.dump();
    }

    void SmartPlaylistQuery::DeserializeResult(const std::string& data) {
        this->SetStatus(db::IQuery::Failed);
        const auto message = Json::parse(data);
        const auto& reply = message.at("result");
        this->resultCode = reply.at("status").get<mc_result>();
        if (this->resultCode == MC_OK) {
            switch (this->operation) {
                case Operation::Schema:
                    this->playlist.definition = reply.at("schema");
                    break;
                case Operation::Select:
                    this->DecodeResult(reply.at("tracks"));
                    break;
                case Operation::Read: {
                    auto received = decodePlaylist(reply.at("playlist"));
                    if (received.id != this->playlist.id || !received.revision || !validName(received.name)) {
                        return;
                    }
                    this->playlist = std::move(received);
                }
                break;
                case Operation::Create:
                case Operation::Update: {
                    const auto id = nonnegative(reply.at("id"));
                    if (id == 0 || (this->operation == Operation::Update && id != this->playlist.id)) {
                        return;
                    }
                    this->playlist.id = id;
                    this->Notify();
                }
                break;
            }
        }
        this->SetStatus(db::IQuery::Finished);
    }
} } } }
