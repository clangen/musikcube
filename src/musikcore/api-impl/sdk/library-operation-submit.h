#pragma once

#include "library-handles.h"
#include <musikcore/plugin/library-operation.h>

namespace musik { namespace core { namespace library {

    template<typename T> mc_library_request BackendRequest(mc_library_operation operation, T& payload) {
        return { sizeof(mc_library_request), MC_LIBRARY_QUERY_VERSION_1, operation, &payload, sizeof(payload), nullptr };
    }

    /* accepted requests own their inputs and deliver one terminal result on the
    context dispatcher. the completion owns the result and borrows the error. */
    mc_result SubmitOperation(Library::Shared view, mc_context* context,
        const mc_library_request& envelope, LibraryBackendCompletion completion, mc_request_id* request, LibraryBackendCopy copy = {}, const void* owner = nullptr);

    mc_result QueueThumbnailRead(Library::Shared view, mc_context* context, int64_t id,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner = nullptr);

    mc_result HandleLibraryChangesAndLookups(Library::Shared view, mc_context* context,
        const mc_library_request& envelope, LibraryBackendCompletion completion, mc_request_id* request,
        const void* owner);

    /* A synchronous worker waits for the selected backend to produce its result. */
    mc_result ExecuteLibraryOperation(Library::Shared view, const mc_library_request& envelope,
        LibraryBackendResult& result);
} } }

namespace musik::core::ffi {
    mc_result submit_library_operation(mc_context* context, const mc_library* library,
    const mc_library_request* request, mc_library_query_completion_fn completion,
    void* user_data, mc_request_id* out_request, const void* owner);
}
