#pragma once

/** @file
 * @brief Register a C++ playback remote plugin.
 */

#include <musikcore/plugin.h>
#include <musikcore/plugin/playback-remote.h>
#include <musikcore/plugin/registration.hpp>

#include <type_traits>
#include <utility>

namespace musik { namespace core { namespace plugin {

    namespace detail {
        template<typename Remote, typename = void>
        struct LibraryNotification {
            static constexpr auto Callback = nullptr;
        };

        template<typename Remote>
        struct LibraryNotification<Remote, std::void_t<decltype(std::declval<Remote&>().LibraryChanged(
            std::declval<const mc_plugin_library_event&>()))>> {
            static void MC_CALL Callback(void* instance, const mc_plugin_library_event* event) {
                static_assert(noexcept(static_cast<Remote*>(instance)->LibraryChanged(*event)),
                    "library notification must not throw");
                if (!event || event->struct_size < sizeof(mc_plugin_library_event) ||
                    event->type != MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED)
                {
                    return;
                }
                const auto* change = event->payload.playlist;
                if (change && change->struct_size >= sizeof(mc_playlist_event) &&
                    change->type <= MC_PLAYLIST_DELETED && change->payload.playlist_id > 0)
                {
                    static_cast<Remote*>(instance)->LibraryChanged(*event);
                }
            }
        };
    }

/** @addtogroup cpp_remote
 * @{
 */

    /**
     * Register the controller that handles media keys, network requests, or other external
     * playback controls. Call this during plugin initialization. When playback is ready,
     * musikcore constructs Remote with the plugin services. Implement `Changed()`,
     * `QueueChanged()`, `Start()`, `RequestStop()`, and `Join()`. The host stops and joins
     * the controller before destroying it. Optionally implement
     * `void LibraryChanged(const mc_plugin_library_event&) noexcept` to observe
     * the local library. Copy any data you need before returning.
     */
    template<typename Remote> mc_result RegisterPlaybackRemote(const mc_plugin_host& host) {
        static_assert(std::is_nothrow_destructible_v<Remote>, "playback remote destruction must not throw");
        static_assert(noexcept(std::declval<Remote&>().Changed(std::declval<const mc_plugin_playback_event&>())),
            "playback remote notification must not throw");
        static_assert(noexcept(std::declval<Remote&>().QueueChanged()), "queue notification must not throw");
        static_assert(noexcept(std::declval<Remote&>().RequestStop()), "playback remote stop must not throw");

        static const mc_playback_remote_vtable methods {
            sizeof(mc_playback_remote_vtable),
            [](void* instance) { delete static_cast<Remote*>(instance); },
            [](void* instance, const mc_plugin_playback_event* event) {
                static_cast<Remote*>(instance)->Changed(*event);
            },
            [](void* instance) { static_cast<Remote*>(instance)->QueueChanged(); },
            [](void* instance, mc_error**) -> mc_result {
                try {
                    return static_cast<Remote*>(instance)->Start();
                }
                catch (...) {
                    return MC_ERROR_PLUGIN;
                }
            },
            [](void* instance) { static_cast<Remote*>(instance)->RequestStop(); },
            [](void* instance, mc_error**) -> mc_result {
                try {
                    return static_cast<Remote*>(instance)->Join();
                }
                catch (...) {
                    return MC_ERROR_PLUGIN;
                }
            },
            detail::LibraryNotification<Remote>::Callback,
        };

        static const mc_playback_remote_factory factory {
            sizeof(mc_playback_remote_factory),
            nullptr,
            &methods,
            [](void*, const mc_plugin_services* services, void** instance, mc_error**) -> mc_result {
                try {
                    *instance = new Remote(*services);
                    return MC_OK;
                }
                catch (...) {
                    return MC_ERROR_PLUGIN;
                }
            },
        };

        return RegisterPlaybackRemote(host, factory);
    }

/** @} */

} } }
