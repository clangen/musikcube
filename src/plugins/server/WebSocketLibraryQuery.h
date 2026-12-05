#pragma once

#include "../LibraryQuery.h"

inline std::optional<int64_t> WaitForLibraryInt(const LibraryOperations& library, const mc_library_request& request,
    mc_result* outcome = nullptr)
{
    return WaitForLibraryValue<int64_t>(library, request, [](const mc_library_query_result& result) {
        return *static_cast<const int64_t*>(result.payload);
    }, outcome);
}

inline mc_track_list* ResolveLibraryExternalIds(const LibraryOperations& library, const mc_string_view* ids, size_t count) {
    const mc_library_external_ids payload { .ids = ids, .count = count };
    return WaitForLibraryQuery<mc_track_list>(library, LibraryQuery(MC_LIBRARY_OPERATION_RESOLVE_EXTERNAL_IDS, payload));
}
