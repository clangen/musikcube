#pragma once

#include <musikcore/plugin/library-operation.h>
#include <functional>
#include <memory>
#include <variant>
#include <vector>

namespace musik { namespace core { namespace library {
    class Library;
    using LibraryBackendResult = std::variant<std::monostate, std::unique_ptr<mc_track_list>,
        std::unique_ptr<mc_track_page>, std::vector<uint8_t>, std::shared_ptr<void>, int64_t>;
    using LibraryBackendCompletion = std::function<void(mc_result, LibraryBackendResult, const mc_error*)>;
    using LibraryBackendCopy = std::function<mc_result(const mc_library_result&, LibraryBackendResult&)>;
    using LibraryOperationHandler = std::function<mc_result(std::shared_ptr<const Library>, mc_context*,
        const mc_library_request&, LibraryBackendCompletion, mc_request_id*, LibraryBackendCopy, const void*)>;

    inline bool IsLibraryBackendMutation(mc_library_operation operation) {
        switch (operation) {
            case MC_LIBRARY_OPERATION_SAVE_PLAYLIST:
            case MC_LIBRARY_OPERATION_RENAME_PLAYLIST:
            case MC_LIBRARY_OPERATION_DELETE_PLAYLIST:
            case MC_LIBRARY_OPERATION_APPEND_PLAYLIST:
            case MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ENTRIES:
            case MC_LIBRARY_OPERATION_MOVE_PLAYLIST_ROWS:
            case MC_LIBRARY_OPERATION_REMOVE_PLAYLIST_ROWS:
            case MC_LIBRARY_OPERATION_SET_TRACK_RATING:
            case MC_LIBRARY_OPERATION_MARK_TRACK_PLAYED:
                return true;
            default:
                return false;
        }
    }

    mc_result DispatchBuiltinLibraryRequest(std::shared_ptr<const Library>, mc_context*, const mc_library_request&,
        LibraryBackendCompletion, mc_request_id*, LibraryBackendCopy, const void*);
} } }
