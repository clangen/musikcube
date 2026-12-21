#pragma once

#include "TrackListQueryBase.h"
#include <musikcore/library/LibraryService.h>
#include <musikcore/library.h>

namespace musik { namespace core { namespace library { namespace query {

    /* keep the same owned definition through validation, persistence and transport.
    the C views are constructed only when delivering the result. */
    struct SmartPlaylist {
        int64_t id = 0;
        std::string name;
        std::optional<int32_t> source;
        uint64_t revision = 0;
        nlohmann::json definition;
    };

    class SmartPlaylistQuery final : public TrackListQueryBase {
    public:
        /* these operation values are part of the version-one wire format. */
        enum class Operation { Schema = 0, Select = 1, Read = 2, Create = 3, Update = 4 };
        static const std::string kQueryName;

        SmartPlaylistQuery(LibraryService::Shared service, Operation operation, SmartPlaylist playlist);
        static std::shared_ptr<SmartPlaylistQuery> DeserializeQuery(
            LibraryService::Shared service, const nlohmann::json& request);

        std::string Name() override { return kQueryName; }
        std::string SerializeQuery() override;
        std::string SerializeResult() override;
        void DeserializeResult(const std::string& data) override;
        const SmartPlaylist& Playlist() const { return this->playlist; }

    protected:
        bool OnRun(db::Connection& connection) override;

    private:
        mc_result Read(db::Connection& connection, SmartPlaylist& result);
        mc_result Write(db::Connection& connection);
        void Notify();

        LibraryService::Shared service;
        Operation operation;
        SmartPlaylist playlist;
    };

    /* callers keep the statement positioned on the row until evaluation
    completes, so the definition and its matching tracks share one snapshot. */
    mc_result ParseStoredPredicateQuery(std::string_view text, nlohmann::json& definition);

} } } }
