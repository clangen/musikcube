#pragma once

#include "context-internal.h"
#include "scoped-library-request.h"
#include "../common/error.h"

namespace musik { namespace core { namespace ffi { namespace detail {
    template<class Callback>
    auto libraryCompletion(const char* operation, Callback callback, void* data) {
        return [operation, callback = std::move(callback), data](mc_result status, auto* output) {
            const CompletionError error(status, operation);
            callback(status, output, error.Get(), data);
        };
    }

    template<typename Result, typename Work, typename Completion>
    mc_result readLibrary(const LibraryRequestContext& requestContext, Work work, Completion callback,
        mc_request_id* request)
    {
        const auto output = std::make_shared<std::unique_ptr<Result>>();
        auto read = [=](std::stop_token stop) -> mc_result {
            return requestContext.IsCurrent() ? work(*output, stop) : MC_ERROR_CANCELLED;
        };

        auto completion = [=](mc_result status) {
            if (status == MC_ERROR_BUSY && requestContext.library->Service()) {
                /* a retained library stops admitting work after the service closes. */
                status = MC_ERROR_IO;
            }
            callback(status, status == MC_OK ? output->release() : nullptr);
        };

        return requestContext.Read(requestContext.library->Dispatcher(), read, completion, request);
    }
} } } }
