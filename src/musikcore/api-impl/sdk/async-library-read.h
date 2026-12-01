#pragma once

#include "library-handles.h"
#include "scoped-library-request.h"
#include "../common/error.h"

namespace musik { namespace core { namespace ffi { namespace detail {
    /* action labels have static lifetime so successful requests need no extra
    diagnostic allocation while retaining the label through dispatch. */
    template<typename Result, typename Work, typename Completion>
    mc_result submitAsyncLibraryRead(mc_context* context, const char* operation, Work work, Completion completion,
        void* user_data, mc_request_id* out_request, const void* owner = nullptr,
        std::shared_ptr<musik::core::library::LibraryScopeState> scopeState = {},
        std::shared_ptr<const library::query::LibraryQueryScope> snapshot = {}) {
        const auto scopeRequest = scopeState ? ScopedLibraryRequest::Create(scopeState, snapshot) : nullptr;
        const auto output = std::make_shared<std::unique_ptr<Result>>();
        const auto canceled = std::make_shared<std::atomic_bool>(false);
        const auto status = submit_request(
            context,
            [=]() -> mc_result {
                if (scopeState && !scopeState->IsCurrent(snapshot)) {
                    return MC_ERROR_CANCELLED;
                }
                return work(*output, *canceled);
            },
            [=, keepScope = scopeRequest](mc_result result, void* data) {
                if (scopeState && !scopeState->AdmitCompletion(snapshot)) {
                    result = MC_ERROR_CANCELLED;
                }
                const CompletionError error(result, operation);
                completion(result, result == MC_OK ? output->release() : nullptr, error.Get(), data);
            },
            user_data, out_request, canceled, RequestEffect::Read, owner);
        if (status == MC_OK && scopeRequest) {
            scopeRequest->Bind(context, *out_request);
        }
        return status;
    }

} } } }
