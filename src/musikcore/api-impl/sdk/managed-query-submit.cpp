#include "managed-query-submit.h"
#include "scoped-library-request.h"
#include <musikcore/library/RemoteLibraryBackend.h>

namespace musik { namespace core { namespace ffi { namespace detail {
    namespace query = library::query;
    using library::RemoteLibraryBackend;

    mc_result ScheduleManagedQuery(const library::LibraryView& view, mc_context* context,
        std::shared_ptr<query::QueryBase> command, std::function<mc_result()> collect, RequestCompletion complete,
        void* data, mc_request_id* request, RequestEffect effect, std::shared_ptr<musik::core::library::LibraryScopeState> scope,
        const void* owner)
    {
        const auto backend = view.NativeBackend();
        if (!backend) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto snapshot = scope ? scope->Capture() : nullptr;
        if (snapshot) {
            command->SetScope(*snapshot);
        }
        const auto scopedRequest = scope ? ScopedLibraryRequest::Create(scope, snapshot) : nullptr;
        auto deliver = [scope, snapshot, scopedRequest, complete = std::move(complete)](mc_result status, void* data) {
            complete(scope && !scope->AdmitCompletion(snapshot) ? MC_ERROR_CANCELLED : status, data);
        };
        if (view.Kind() == musik::core::LibraryBackend::Type::Local) {
            const auto status = submit_request(
                context,
                [=]() -> mc_result {
                    if (scope && !scope->IsCurrent(snapshot)) {
                        return MC_ERROR_CANCELLED;
                    }
                    if (backend->EnqueueAndWait(command, kWaitIndefinite) < 0 ||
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

        const auto remote = std::static_pointer_cast<RemoteLibraryBackend>(backend);
        const auto canceled = (owner || scope) ? std::make_shared<std::atomic_bool>(false) : nullptr;
        std::function<void()> discard;
        if (canceled) {
            discard = [remote, command] {
                remote->DiscardConnectionQuery(command);
            };
        }
        std::function<void(mc_result)> finish;
        const auto status = reserve_external_request(
            context, std::move(deliver), data, request, finish, effect, canceled, owner, std::move(discard));
        if (status != MC_OK) {
            return status;
        }
        if (scopedRequest) {
            scopedRequest->Bind(context, *request);
        }

        /* reserve first so that even immediate admission failures reach the context dispatcher. */
        const auto submitted = exception_barrier(nullptr, [&]() -> mc_result {
            const auto admission = remote->EnqueueForConnection(command, view.RemoteGeneration(), [=](const auto&) {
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
            using Admission = RemoteLibraryBackend::ConnectionQueryStatus;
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
