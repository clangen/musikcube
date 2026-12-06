#include "context-internal.h"
#include "../common/error.h"
#include "../common/primitives.h"
#include <algorithm>

namespace {
    std::atomic<bool> context_active{ false };
    bool valid_directory(mc_string_view directory) {
        return musik::core::ffi::valid_text(directory);
    }
}

mc_result MC_CALL mc_context_get_services(const mc_context* context, mc_services* out_services) {
    if (!context || !out_services) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_services = context->services;
    return MC_OK;
}

mc_result MC_CALL mc_context_create(
    const mc_context_options *options, mc_context **out_context, mc_error **out_error) {
    using musik::core::ffi::exception_barrier;
    using musik::core::ffi::fail;
    using musik::core::ffi::read_option;

    /* Preserve an existing owned error instead of losing the caller's handle. */
    if (out_error && *out_error) return MC_ERROR_INVALID_ARGUMENT;
    return exception_barrier(out_error, [&]() -> mc_result {
        /* Never overwrite a live owner, including the currently active context. */
        if (!out_context || *out_context) {
            return fail(MC_ERROR_INVALID_ARGUMENT, "Context output must be empty", out_error);
        }

        /* Validate the options prefix and negotiate the ABI version. */
        if (options && options->struct_size < sizeof(options->struct_size)) {
            return fail(MC_ERROR_INVALID_ARGUMENT, "Context options are too small", out_error);
        }

        const auto version = read_option(options, &mc_context_options::requested_abi_version,
            offsetof(mc_context_options, requested_abi_version));
        if (version && (MC_ABI_VERSION_MAJOR(version) != MC_ABI_VERSION_MAJOR(MC_ABI_VERSION) ||
            MC_ABI_VERSION_MINOR(version) > MC_ABI_VERSION_MINOR(MC_ABI_VERSION))) {
            return fail(MC_ERROR_UNSUPPORTED, "Unsupported ABI version", out_error);
        }

        const auto flags = read_option(options, &mc_context_options::flags, offsetof(mc_context_options, flags));
        if (flags & ~(MC_CONTEXT_ENABLE_LOGGING | MC_CONTEXT_START_LOCAL)) {
            return fail(MC_ERROR_UNSUPPORTED, "Unsupported context flags", out_error);
        }

        /* an omitted field preserves the ergonomic full-engine default; explicit
        zero opts out. expansion happens before validating dependent options. */
        mc_services services = MC_SERVICE_ALL;
        if (options && options->struct_size >= offsetof(mc_context_options, services) + sizeof(options->services)) {
            services = options->services;
        }
        if (services & ~MC_SERVICE_ALL) {
            return fail(MC_ERROR_UNSUPPORTED, "Unsupported context services", out_error);
        }
        if (services & (MC_SERVICE_INDEXER | MC_SERVICE_PLAYBACK)) {
            services |= MC_SERVICE_LIBRARY | MC_SERVICE_PLUGINS;
        }
        if ((flags & MC_CONTEXT_ENABLE_LOGGING) && !services) {
            return fail(MC_ERROR_UNSUPPORTED, "Logging requires a context service", out_error);
        }
        if ((flags & MC_CONTEXT_START_LOCAL) && !(services & MC_SERVICE_LIBRARY)) {
            return fail(MC_ERROR_UNSUPPORTED, "Local startup requires the library service", out_error);
        }

        /* Check that the optional plugin directory can be copied. */
        const auto plugins = read_option(options, &mc_context_options::plugin_directory,
            offsetof(mc_context_options, plugin_directory));
        if (!valid_directory(plugins)) {
            return fail(MC_ERROR_INVALID_ARGUMENT, "Invalid directory view", out_error);
        }

        /* Avoid allocating a context when the process slot is already occupied. */
        if (context_active.load()) {
            return fail(MC_ERROR_BUSY, "A context is already active", out_error);
        }

        /* Normalize limits once, including options from older callers. */
        const auto default_limit = read_option(options, &mc_context_options::track_query_default_limit,
            offsetof(mc_context_options, track_query_default_limit));
        const auto max_limit = read_option(options, &mc_context_options::track_query_max_limit,
            offsetof(mc_context_options, track_query_max_limit));
        const auto max_fields = read_option(options, &mc_context_options::track_query_max_fields,
            offsetof(mc_context_options, track_query_max_fields));
        const auto row_cap = static_cast<size_t>(max_limit > 0 ? max_limit : MC_TRACK_QUERY_MAX_LIMIT);
        const auto default_rows = static_cast<size_t>(default_limit > 0 ? default_limit : MC_TRACK_QUERY_DEFAULT_LIMIT);
        const auto field_cap = static_cast<size_t>(max_fields > 0 ? max_fields : MC_TRACK_QUERY_MAX_FIELDS);

        /* Claim the process slot after allocations succeed. */
        std::unique_ptr<mc_context> context(new mc_context{
            std::string(plugins.length ? plugins.data : "", plugins.length),
            read_option(options, &mc_context_options::wakeup, offsetof(mc_context_options, wakeup)),
            read_option(options, &mc_context_options::wakeup_user_data, offsetof(mc_context_options, wakeup_user_data)),
            { std::min(default_rows, row_cap), row_cap, field_cap }, services
        });
        if (context_active.exchange(true)) {
            return fail(MC_ERROR_BUSY, "A context is already active", out_error);
        }

        if (services != MC_SERVICE_NONE) {
            try {
                context->runtime = musik::core::ffi::make_context_runtime();
                if (!context->runtime) {
                    context_active.store(false);
                    return fail(MC_ERROR_UNSUPPORTED, "This build has no managed runtime", out_error);
                }
                context->dispatch.owner = std::this_thread::get_id();
                const auto log = read_option(options, &mc_context_options::log, offsetof(mc_context_options, log));
                const auto logData = read_option(options, &mc_context_options::log_user_data,
                    offsetof(mc_context_options, log_user_data));
                context->runtime->Start(*context, context->plugin_directory, services, flags, log, logData);
            }
            catch (const std::system_error& error) {
                auto* failed = context.release();
                if (mc_context_destroy(&failed) != MC_OK) {
                    mc_context_destroy(&failed);
                }
                return fail(MC_ERROR_IO, error.what(), out_error);
            }
            catch (const std::invalid_argument& error) {
                auto* failed = context.release();
                if (mc_context_destroy(&failed) != MC_OK) {
                    /* cleanup ran to completion; retry only releases the stopped owner. */
                    mc_context_destroy(&failed);
                }
                return fail(MC_ERROR_INVALID_ARGUMENT, error.what(), out_error);
            }
            catch (...) {
                auto* failed = context.release();
                if (mc_context_destroy(&failed) != MC_OK) {
                    /* cleanup ran to completion; retry only releases the stopped owner. */
                    mc_context_destroy(&failed);
                }
                throw;
            }
        }

        *out_context = context.release();
        return MC_OK;
    });
}

mc_result MC_CALL mc_context_destroy(mc_context **context) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!context || !*context) return MC_OK;
        const auto status = mc_context_shutdown(*context);
        if (status != MC_OK) return status;

        /* deleting the context destroys weakRefOwner first. its destructor waits for
        existing locks and clears the context pointer seen by all weak references before runtime teardown. */
        delete *context;
        *context = nullptr;
        context_active.store(false);
        return MC_OK;
    });
}
