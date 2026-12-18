#ifndef MUSIKCORE_VISUALIZER_HPP
#define MUSIKCORE_VISUALIZER_HPP

#include <musikcore/context.hpp>
#include <musikcore/visualizer.h>

#include <vector>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_visualizer
     * @{
     */

    /**
     * Return copies of the available visualizer names in display order. Throws Error on failure.
     * @thread_any
     */
    inline std::vector<std::string> ListVisualizers(Context& context) {
        std::vector<std::string> result;
        const auto status = mc_visualizer_list(context.Get(), [](void* data, const mc_string_view* names, size_t count) {
            auto& list = *static_cast<std::vector<std::string>*>(data);
            list.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                list.emplace_back(AsStringView(names[i]));
            }
        }, &result);
        if (status != MC_OK) {
            throw Error(status);
        }
        return result;
    }

    /**
     * Show the visualizer at this zero-based position in the list.
     * @thread_any
     */
    inline mc_result ShowVisualizer(Context& context, size_t index) {
        return mc_visualizer_show(context.Get(), index);
    }

    /**
     * Hide the open visualizer. Returns MC_ERROR_NOT_FOUND if none is visible.
     * @thread_any
     */
    inline mc_result HideVisualizer(Context& context) {
        return mc_visualizer_hide(context.Get());
    }

    /** @} */
} } }

#endif
