#ifndef MUSIKCORE_INDEXER_HPP
#define MUSIKCORE_INDEXER_HPP

#include <musikcore/context.hpp>
#include <musikcore/indexer.h>
#include <vector>

namespace musik { namespace core { namespace api {
    /** @addtogroup cpp_indexer
     * @{
     */

    /** Controls the local indexer. Keep the context alive while using this object or its copies. */
    class Indexer {
    public:
        /**
         * Access the local indexer through this context.
         * @thread_any
         */
        explicit Indexer(Context& context) : context(context) {}

        /**
         * Read the scan state. Returns MC_INDEXER_STOPPED if the state cannot be read.
         * @thread_any
         */
        mc_indexer_state State() const {
            mc_indexer_state state = MC_INDEXER_STOPPED;
            mc_indexer_get_state(this->context.Get(), &state);
            return state;
        }

        /**
         * Return copies of the configured paths. An unavailable indexer yields an empty list.
         * Other failures throw Error.
         * @thread_any
         */
        std::vector<std::string> Paths() const {
            std::vector<std::string> paths;
            const auto status = mc_indexer_read_paths(this->context.Get(),
                [](void* data, const char* const* values, size_t count) {
                    auto& paths = *static_cast<std::vector<std::string>*>(data);
                    paths.reserve(count);
                    for (size_t i = 0; i < count; ++i) {
                        paths.emplace_back(values[i]);
                    }
                }, &paths);
            if (status != MC_OK && status != MC_ERROR_UNSUPPORTED) {
                throw Error(status);
            }
            return paths;
        }

        /**
         * Add a directory to the list of scan locations.
         * @thread_any
         */
        mc_result AddPath(std::string_view path) {
            if (detail::hasEmbeddedNull(path)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return mc_indexer_add_path(this->context.Get(), std::string(path).c_str());
        }

        /**
         * Remove a directory from the list of scan locations.
         * @thread_any
         */
        mc_result RemovePath(std::string_view path) {
            if (detail::hasEmbeddedNull(path)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return mc_indexer_remove_path(this->context.Get(), std::string(path).c_str());
        }

        /**
         * Queue a scan. Register a callback first to observe its progress and completion.
         * @thread_any
         */
        mc_result Schedule(mc_indexer_scan scan) {
            return mc_indexer_schedule(this->context.Get(), scan);
        }

        /**
         * Request cancellation and discard scans already queued. Changes already saved are kept.
         * @thread_any
         */
        mc_result Cancel() {
            return mc_indexer_cancel(this->context.Get());
        }

        /** Register a listener on the context dispatcher. Keep the returned listener alive. @thread_any */
        [[nodiscard]] Listener RegisterListener(std::function<void(const mc_indexer_event&)> callback) {
            return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
                return mc_indexer_register_listener(this->context.Get(), invoke, data, out);
            });
        }

    private:
        Context& context;
    };
    /** @} */
} } }

#endif
