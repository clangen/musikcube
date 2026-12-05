#pragma once

#include <musikcore/plugin/services.h>
#include <future>
#include <memory>
#include <optional>

class LibraryOperations {
public:
    LibraryOperations() = default;
    explicit LibraryOperations(const mc_plugin_services& services) : services(&services) {}

    const mc_library* Get() const { return this->services ? this->services->library : nullptr; }

    mc_result SubmitOperation(const mc_library_request& request, mc_library_query_completion_fn completion,
        void* data, mc_request_id* id, const mc_library* target = nullptr) const
    {
        if (!this->services || !this->services->library_submit_operation_async) {
            if (id) {
                *id = 0;
            }
            return MC_ERROR_UNSUPPORTED;
        }
        return this->services->library_submit_operation_async(this->services->request_context,
            target ? target : Get(), &request, completion, data, id);
    }

private:
    const mc_plugin_services* services = nullptr;
};

/* the host settles owned requests before joining the plugin's workers.
   wait only on a worker, while the host dispatcher can deliver completion. */
template<typename Result, typename Capture>
std::optional<Result> WaitForLibraryValue(const LibraryOperations& library, const mc_library_request& request,
    Capture capture, mc_result* outcome = nullptr, const mc_library* target = nullptr)
{
    struct Pending {
        Capture capture;
        mc_result* outcome;
        std::promise<std::optional<Result>> completion;
    };
    auto state = std::make_unique<Pending>(Pending { std::move(capture), outcome, {} });
    auto future = state->completion.get_future();
    auto* pending = state.release();
    mc_request_id id = 0;
    const auto status = library.SubmitOperation(request,
        [](mc_result status, const mc_library_query_result* result, const mc_error*, void* data) {
            const std::unique_ptr<Pending> state(static_cast<Pending*>(data));
            if (state->outcome) {
                *state->outcome = status;
            }
            try {
                if (status == MC_OK && result) {
                    state->completion.set_value(state->capture(*result));
                }
                else {
                    state->completion.set_value(std::nullopt);
                }
            }
            catch (...) {
                state->completion.set_exception(std::current_exception());
            }
        }, pending, &id, target);
    if (status != MC_OK) {
        delete pending;
        if (outcome) {
            *outcome = status;
        }
        return std::nullopt;
    }
    return future.get();
}

template<typename Result>
Result* WaitForLibraryQuery(const LibraryOperations& library, const mc_library_request& request) {
    return WaitForLibraryValue<Result*>(library, request, [](const mc_library_query_result& result) {
        return static_cast<Result*>(result.payload);
    }).value_or(nullptr);
}

template<typename Payload>
mc_library_request LibraryQuery(mc_library_operation operation, const Payload& payload,
    const mc_library_scope* scope = nullptr)
{
    return { sizeof(mc_library_request), MC_LIBRARY_QUERY_VERSION_1, operation,
        &payload, sizeof(payload), scope };
}
