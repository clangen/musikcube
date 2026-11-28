#pragma once

#include "library-handles.h"
#include "request.h"
#include "../common/error.h"
#include <musikcore/library/QueryBase.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    /* callbacks retain the typed command and result until the request completes.
    transport scheduling needs only the base query and the two completion steps. */
    mc_result ScheduleManagedQuery(const library::LibraryView& view, mc_context* context,
        std::shared_ptr<library::query::QueryBase> command, std::function<mc_result()> collect,
        RequestCompletion complete, void* data, mc_request_id* request, RequestEffect effect,
        std::shared_ptr<musik::core::library::LibraryScopeState> scope, const void* owner);

    template<typename Result, typename Command, typename Convert, typename Completion>
    mc_result submitManaged(const library::LibraryView& view, mc_context* context, const char* operation,
        std::shared_ptr<Command> command, Convert convert, Completion completion, void* data, mc_request_id* request,
        RequestEffect effect = RequestEffect::Read, std::shared_ptr<musik::core::library::LibraryScopeState> scope = {},
        const void* owner = nullptr)
    {
        const auto output = std::make_shared<std::unique_ptr<Result>>();
        if (effect == RequestEffect::Mutation) {
            *output = std::make_unique<Result>();
        }
        return ScheduleManagedQuery(
            view, context, command,
            [command, convert = std::move(convert), output] {
                return convert(*command, *output);
            },
            [operation, completion = std::move(completion), output](mc_result status, void* userData) {
                const CompletionError error(status, operation);
                completion(status, status == MC_OK ? output->release() : nullptr, error.Get(), userData);
            },
            data, request, effect, std::move(scope), owner);
    }
} } } }
