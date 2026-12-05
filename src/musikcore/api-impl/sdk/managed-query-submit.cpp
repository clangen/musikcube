#include "managed-query-submit.h"
#include "scoped-library-request.h"
#include <musikcore/library/RemoteLibraryService.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    namespace query = library::query;
    using library::RemoteLibraryService;

    mc_result ScheduleManagedQuery(const library::Library& view, mc_context* context,
        std::shared_ptr<query::QueryBase> command, std::function<mc_result()> collect, RequestCompletion complete,
        void* data, mc_request_id* request, RequestEffect effect, std::shared_ptr<musik::core::library::LibraryScopeState> scope,
        const void* owner, std::shared_ptr<const query::LibraryQueryScope> snapshot)
    {
        const auto backend = view.Service();
        if (!backend) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (scope && !snapshot) {
            snapshot = scope->Capture();
            command->SetScope(*snapshot);
        }
        const auto scopedRequest = scope ? ScopedLibraryRequest::Create(scope, snapshot) : nullptr;
        auto deliver = [scopedRequest, complete = std::move(complete)](mc_result status, void* data) {
            complete(scopedRequest ? scopedRequest->CompletionStatus(status) : status, data);
        };
        if (view.Reader()) {
            const auto status = submit_request(
                context,
                [=]() -> mc_result {
                    if (scopedRequest && !scopedRequest->IsCurrent()) {
                        return MC_ERROR_CANCELLED;
                    }
                    if (!backend->EnqueueAndWait(command, kWaitIndefinite) ||
                        command->GetStatus() != db::IQuery::Finished)
                    {
                        return MC_ERROR_IO;
                    }
                    return collect();
                },
                std::move(deliver), data, request, {}, effect, owner);
            if (status == MC_OK && scopedRequest) {
                scopedRequest->Bind(context, *request);
            }
            return status;
        }

        const auto remote = std::static_pointer_cast<RemoteLibraryService>(backend);
        const auto canceled = context && (owner || scope) ? std::make_shared<std::atomic_bool>(false) : nullptr;
        std::function<void()> discard;
        if (canceled) {
            discard = [remote, command] {
                remote->DiscardConnectionQuery(command);
            };
        }
        std::function<void(mc_result)> finish;
        if (context) {
            const auto status = reserve_external_request(context, std::move(deliver), data, request, finish,
                effect, canceled, owner, std::move(discard));
            if (status != MC_OK) return status;
            if (scopedRequest) scopedRequest->Bind(context, *request);
        }
        else {
            finish = [deliver = std::move(deliver), data](mc_result status) { deliver(status, data); };
        }

        /* reserve first so that even immediate admission failures reach the context dispatcher. */
        const auto submitted = exception_barrier(nullptr, [&]() -> mc_result {
            const auto admission = remote->EnqueueForConnection(command, view.ConnectionVersion(), [=](const auto&) {
                finish(exception_barrier(nullptr, [&]() -> mc_result {
                    if (command->GetStatus() != db::IQuery::Finished) {
                        return effect == RequestEffect::Mutation ? MC_ERROR_OUTCOME_UNKNOWN : MC_ERROR_IO;
                    }
                    return collect();
                }));
            });
            /* cancellation can precede transport admission. drop the newly admitted slot in that case. */
            if (canceled && canceled->load()) {
                remote->DiscardConnectionQuery(command);
                return MC_ERROR_CANCELLED;
            }
            using Admission = RemoteLibraryService::ConnectionQueryStatus;
            if (admission == Admission::Busy) {
                return MC_ERROR_BUSY;
            }
            return admission == Admission::Accepted ? MC_OK : MC_ERROR_IO;
        });
        if (submitted != MC_OK) {
            finish(submitted);
        }
        return MC_OK;
    }
} } } }
