#pragma once

#include "WebSocketLibraryQuery.h"

#include <nlohmann/json.hpp>
#include <string_view>
#include <vector>

namespace websocket_library {
    struct LibraryQueryScope {
        mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
        mc_library_source_filter sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
        std::optional<std::vector<int32_t>> ids;

        bool Read(const nlohmann::json* options);
    };

    const nlohmann::json* queryScope(const nlohmann::json& options);

    template<typename Result, typename Payload>
    Result* readScoped(const LibraryOperations& library, mc_library_operation operation, const Payload& payload,
        const nlohmann::json* wireScope)
    {
        LibraryQueryScope scope;
        return scope.Read(wireScope)
            ? WaitForLibraryQuery<Result>(library, LibraryQuery(operation, payload, &scope.scope))
            : nullptr;
    }

    std::optional<nlohmann::json> queryTracks(const LibraryOperations& library, const nlohmann::json& query);
    std::optional<nlohmann::json> queryLibraryBrowse(
        const LibraryOperations& library, std::string_view name, const nlohmann::json& options);
    std::optional<nlohmann::json> queryPlaylist(
        const LibraryOperations& library, std::string_view name, const nlohmann::json& options);
}
