#include "ConfiguredLibraries.h"
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/api-impl/sdk/request.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/debug.h>
#include <mutex>

namespace musik { namespace core { namespace library { namespace backend {
    namespace {
        using Factory = ffi::PluginRegistry::Capability<mc_library_factory>;
        /* request owner used to drain library callbacks before unloading the modules. */
        constexpr char libraryRequestOwner = 0;

        /* the completion owns this record until the plugin returns its borrowed result. */
        struct PendingRead {
            mc_library_operation operation;
            LibraryBackendCopy copy;
            std::shared_ptr<LibraryBackendResult> output;
            std::shared_ptr<std::atomic_bool> cancelled;
            std::function<void(mc_result)> finish;
        };

        void MC_CALL receive(void* data, const mc_library_result* reply) {
            const std::unique_ptr<PendingRead> pending(static_cast<PendingRead*>(data));
            const auto status = ffi::exception_barrier(nullptr, [&]() -> mc_result {
                if (pending->cancelled->load()) {
                    return MC_ERROR_CANCELLED;
                }
                if (!reply) {
                    return MC_ERROR_PLUGIN;
                }
                if (reply->struct_size != sizeof(*reply) || reply->version != MC_LIBRARY_QUERY_VERSION_1 ||
                    reply->operation != pending->operation) {
                    return MC_ERROR_PLUGIN;
                }
                if (reply->status != MC_OK) {
                    return reply->payload || reply->payload_size || reply->status == MC_ERROR_IN_FLIGHT
                        ? MC_ERROR_PLUGIN : reply->status;
                }
                return pending->copy(*reply, *pending->output);
            });
            pending->finish(status);
        }

        class PluginInstance final : public OpenLibraryInstance {
        public:
            struct State {
                explicit State(Factory factory) : factory(std::move(factory)) {}
                Factory factory;
                void* instance = nullptr;
                std::mutex mutex;
                mc_request_id next = 0;
                std::atomic_bool open { true };
            };

            PluginInstance(std::string id, Factory factory)
            : id(std::move(id)), state(std::make_shared<State>(std::move(factory))) {}

            ~PluginInstance() override {
                std::lock_guard lock(this->state->mutex);
                this->state->open.store(false);
                if (this->state->instance) {
                    this->state->factory.InvokeCallback("library backend teardown failed", [&](const auto& table) {
                        table.instance_api->quiesce(this->state->instance);
                        table.instance_api->destroy(this->state->instance);
                    });
                    this->state->instance = nullptr;
                }
            }

            mc_result Initialize(const std::string& settings) {
                return this->state->factory.Invoke([&](const auto& table) -> mc_result {
                    const auto status = table.create(table.context, { this->id.data(), this->id.size() },
                        { settings.data(), settings.size() }, &this->state->instance);
                    if (status != MC_OK || !this->state->instance) {
                        return status == MC_OK ? MC_ERROR_PLUGIN : status;
                    }
                    return MC_OK;
                });
            }

            mc_result OpenView(Library::Shared& view) override {
                view = std::make_shared<Library>(this->id, [state = this->state](Library::Shared,
                    mc_context* context, const mc_library_request& envelope,
                    LibraryBackendCompletion completion, mc_request_id* request, LibraryBackendCopy copy, const void* owner) {
                    return Submit(state, context, envelope, std::move(completion), request, std::move(copy), owner);
                }, std::shared_ptr<const std::atomic_bool>(this->state, &this->state->open), this->id);
                return MC_OK;
            }

        private:
            static mc_result Submit(const std::shared_ptr<State>& state, mc_context* context,
                const mc_library_request& envelope, LibraryBackendCompletion completion, mc_request_id* request, LibraryBackendCopy copy, const void* owner)
            {
                std::lock_guard lock(state->mutex);
                if (!state->instance) {
                    return MC_ERROR_CANCELLED;
                }
                const auto output = std::make_shared<LibraryBackendResult>();
                auto pending = std::make_unique<PendingRead>();
                pending->operation = envelope.operation;
                pending->copy = std::move(copy);
                pending->output = output;
                if (state->next == UINT64_MAX) {
                    return MC_ERROR_QUEUE_FULL;
                }
                const auto id = ++state->next;
                const auto cancelled = std::make_shared<std::atomic_bool>(false);
                pending->cancelled = cancelled;
                auto deliver = [state, output, completion = std::move(completion)](mc_result status, void*) {
                    if (status == MC_OK && !state->open.load()) {
                        status = MC_ERROR_CANCELLED;
                    }
                    const ffi::CompletionError error(status, "Read library");
                    completion(status, status == MC_OK ? std::move(*output) : LibraryBackendResult {}, error.Get());
                };
                if (context) {
                    const auto status = ffi::reserve_external_request(context, std::move(deliver), nullptr, request,
                        pending->finish, IsLibraryBackendMutation(envelope.operation) ? ffi::RequestEffect::Mutation : ffi::RequestEffect::Read,
                        cancelled, owner ? owner : &libraryRequestOwner, [state, id] {
                            std::lock_guard lock(state->mutex);
                            if (state->instance) {
                                state->factory.InvokeCallback("library cancellation failed", [&](const auto& table) {
                                    table.instance_api->cancel(state->instance, id);
                                });
                            }
                        });
                    if (status != MC_OK) return status;
                }
                else {
                    pending->finish = [deliver = std::move(deliver)](mc_result status) { deliver(status, nullptr); };
                }
                /* the provider may complete inline and release the pending record before submit returns. */
                auto* callback = pending.release();
                mc_result admitted = MC_ERROR_PLUGIN;
                state->factory.InvokeCallback("library submission threw with unknown request ownership", [&](const auto& table) {
                    admitted = table.instance_api->submit_operation(state->instance, id, &envelope, receive, callback);
                });
                if (admitted != MC_OK) {
                    pending.reset(callback);
                    pending->finish(admitted);
                }
                return MC_OK;
            }

            std::string id;
            std::shared_ptr<State> state;
        };
    }

    void DrainPluginLibraryRequests(mc_context& context) noexcept {
        ffi::cancel_owned_requests(context, &libraryRequestOwner);
    }

    mc_result RegisterPluginLibraryFactories(ConfiguredLibraries& libraries) {
        for (const auto& provider : plugin::ListLibraryBackendFactories()) {
            const auto status = libraries.RegisterFactory(provider.id, [factory = std::get<0>(provider.capabilities)](
                const LibraryConfiguration& config, std::unique_ptr<OpenLibraryInstance>& instance) {
                auto candidate = std::make_unique<PluginInstance>(config.id, factory);
                const auto opened = candidate->Initialize(config.settings);
                if (opened == MC_OK) {
                    instance = std::move(candidate);
                }
                return opened;
            });
            if (status == MC_ERROR_BUSY) {
                musik::debug::warning("library backend", "factory identifier already registered: " + provider.id);
            }
            else if (status != MC_OK) {
                return status;
            }
        }
        return MC_OK;
    }
} } } }
