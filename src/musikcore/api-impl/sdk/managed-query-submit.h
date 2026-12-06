#pragma once

#include "async-library-read.h"
#include "request.h"
#include "../common/error.h"
#include <musikcore/library/QueryBase.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    enum class RequestEffect { Read, Mutation };

    using Query = std::shared_ptr<library::query::QueryBase>;
    using Completion = std::function<void(mc_result)>;

    mc_result ScheduleLibraryQuery(const LibraryRequestContext& requestContext, Query command,
        std::function<mc_result()> collect, Completion completion, mc_request_id* request,
        RequestEffect effect);

    template<typename Result, typename Command, typename Convert, typename Callback>
    mc_result submitQuery(const LibraryRequestContext& requestContext, std::shared_ptr<Command> command, Convert convert,
        Callback callback, mc_request_id* request, RequestEffect effect)
    {
        const auto output = std::make_shared<std::unique_ptr<Result>>();
        if (effect == RequestEffect::Mutation) {
            *output = std::make_unique<Result>();
        }
        auto collect = [command, convert = std::move(convert), output] {
            return convert(*command, *output);
        };

        auto completion = [callback = std::move(callback), output](mc_result status) {
            callback(status, status == MC_OK ? output->release() : nullptr);
        };

        return ScheduleLibraryQuery(requestContext, command, collect, completion, request, effect);
    }

    template<typename Result, typename Command, typename Convert, typename Callback>
    mc_result readQuery(const LibraryRequestContext& requestContext, std::shared_ptr<Command> command, Convert convert,
        Callback callback, mc_request_id* request)
    {
        return submitQuery<Result>(requestContext, std::move(command), std::move(convert), std::move(callback),
            request, RequestEffect::Read);
    }

    template<typename Result, typename Command, typename Convert, typename Callback>
    mc_result writeQuery(const LibraryRequestContext& requestContext, std::shared_ptr<Command> command, Convert convert,
        Callback callback, mc_request_id* request)
    {
        return submitQuery<Result>(requestContext, std::move(command), std::move(convert), std::move(callback),
            request, RequestEffect::Mutation);
    }
} } } }
