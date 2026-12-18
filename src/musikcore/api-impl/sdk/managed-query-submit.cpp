#include "managed-query-submit.h"
#include "scoped-library-request.h"
#include "context-internal.h"
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/db/ScopedQueryCancellation.h>
#include <musikcore/library/RemoteLibraryService.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    namespace query = library::query;
    using library::RemoteLibraryService;

    mc_result ScheduleLibraryQuery(const LibraryRequestContext& requestContext, Query command,
        std::function<mc_result()> collect, Completion completion, mc_request_id* request,
        RequestEffect effect)
    {
        const auto backend = requestContext.library->Service();
        if (!backend) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (effect == RequestEffect::Mutation &&
            !ContextRuntime::Accepts(*requestContext.context->mainDispatcher, *requestContext.library))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (requestContext.sourceFilter) {
            command->SetScope(requestContext.sourceFilter->Sources());
        }

        if (requestContext.library->Kind() == musik::core::LibraryService::Type::Local) {
            const auto local = std::static_pointer_cast<library::LocalLibraryService>(backend);
            auto run = [=](std::stop_token stop) -> mc_result {
                if (!requestContext.IsCurrent()) {
                    return MC_ERROR_CANCELLED;
                }
                /* the request already runs on the catalog worker. executing here also
                preserves the normal library notification after a playlist edit. */
                std::optional<db::ScopedQueryCancellation> interrupt;
                if (effect == RequestEffect::Read) {
                    interrupt.emplace(local->GetConnection().NativeHandle(), stop);
                }
                if (!local->EnqueueAndWait(command) || command->GetStatus() != db::IQuery::Finished) {
                    return MC_ERROR_IO;
                }
                return collect();
            };

            return effect == RequestEffect::Read
                ? requestContext.Read(local->CatalogDispatcher(), run, completion, request)
                : requestContext.context->mainDispatcher->Write(local->CatalogDispatcher(), run, completion, request, requestContext.plugin);
        }
        else {
            const auto remote = std::static_pointer_cast<RemoteLibraryService>(backend);
            auto start = [=, connection = requestContext.library->ConnectionVersion()](auto finish, std::stop_token stop) -> mc_result {
                if (!requestContext.IsCurrent()) {
                    return MC_ERROR_CANCELLED;
                }
                auto discard = [library = std::weak_ptr(remote), command] {
                    if (auto remote = library.lock()) {
                        remote->WebSocketClient().DiscardQuery(command);
                    }
                };
                auto interrupt = std::make_shared<std::stop_callback<decltype(discard)>>(stop, discard);
                auto reply = [command, collect, finish, effect, interrupt](const auto&) {
                    finish(exception_barrier(nullptr, [&]() -> mc_result {
                        if (command->GetStatus() != db::IQuery::Finished) {
                            return effect == RequestEffect::Mutation ? MC_ERROR_OUTCOME_UNKNOWN : MC_ERROR_IO;
                        }
                        return collect();
                    }));
                };

                const auto admission = remote->WebSocketClient().EnqueueQuery(command, connection, std::move(reply));
                /* cancellation may have run just before the socket accepted the request. */
                if (stop.stop_requested()) {
                    discard();
                    return MC_ERROR_CANCELLED;
                }
                return admission;
            };

            return effect == RequestEffect::Read
                ? requestContext.Read(start, completion, request)
                : requestContext.context->mainDispatcher->Write(start, completion, request, requestContext.plugin);
        }
    }
} } } }
