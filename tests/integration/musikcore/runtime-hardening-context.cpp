#include "runtime-hardening-cases.h"
#include <musikcore/musikcore.hpp>
#include "../../support/check.h"
#include <musikcore/library/LibraryServices.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>

#include <thread>
#include <future>

namespace runtime_tests {
    using namespace musik::core;

    /* exercise every selection in one process: omitted prerequisites must be
    added, disabled services must stay absent, and teardown must permit a
    different selection next time without retaining scanner/player state. */
    bool checkServices() {
        for (mc_services requested = MC_SERVICE_NONE; requested <= MC_SERVICE_ALL; ++requested) {
            auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
            options.services = requested;
            api::Context context(options);
            const auto effective = requested & (MC_SERVICE_PLAYBACK | MC_SERVICE_INDEXER)
                ? requested | MC_SERVICE_LIBRARY | MC_SERVICE_PLUGINS
                : requested;
            if (!TEST_CHECK(context.Services() == effective)) {
                return false;
            }

            /* a library remains queryable/configurable without a scanner. */
            const bool library = (effective & MC_SERVICE_LIBRARY) != 0;
            if (!TEST_CHECK(context.GetLibrary().has_value() == library) ||
                !TEST_CHECK(context.SelectLibrary(MC_LIBRARY_LOCAL) == (library ? MC_OK : MC_ERROR_UNSUPPORTED)))
            {
                return false;
            }
            if (library &&
                !TEST_CHECK(bool(musik::core::library::DefaultLocalService()->Indexer()) ==
                    bool(effective & MC_SERVICE_INDEXER)))
            {
                return false;
            }

            /* unavailable service calls reject cleanly, including subscriptions. */
            mc_playback* playback = nullptr;
            const bool player = (effective & MC_SERVICE_PLAYBACK) != 0;
            mc_indexer_state state = MC_INDEXER_IDLE;
            mc_subscription* listener = nullptr;
            const auto scanner = effective & MC_SERVICE_INDEXER ? MC_OK : MC_ERROR_UNSUPPORTED;
            if (!TEST_CHECK(mc_context_get_playback(context.Get(), &playback) == (player ? MC_OK : MC_ERROR_UNSUPPORTED)) ||
                !TEST_CHECK(mc_indexer_get_state(context.Get(), &state) == scanner) ||
                !TEST_CHECK(mc_indexer_register_listener(context.Get(), [](void*, const mc_indexer_event*) {}, nullptr, &listener) == scanner))
            {
                mc_playback_destroy(&playback);
                return false;
            }
            mc_unregister_listener(&listener);
            mc_playback_destroy(&playback);

            /* selections are fixed and safe to inspect from a non-owner thread;
            service operations remain restricted to the creating thread. */
            bool offThread = false;
            std::thread reader([&] {
                mc_services observed = MC_SERVICE_NONE;
                offThread = mc_context_get_services(context.Get(), &observed) == MC_OK && observed == effective;
                if (effective) {
                    offThread = offThread && mc_context_shutdown(context.Get()) == MC_ERROR_WRONG_THREAD;
                }
            });
            reader.join();
            if (!TEST_CHECK(offThread) || !TEST_CHECK(context.Dispatch() == MC_OK) ||
                !TEST_CHECK(context.Shutdown() == MC_OK) || !TEST_CHECK(context.Services() == effective) ||
                !TEST_CHECK(context.Close() == MC_OK))
            {
                return false;
            }
        }

        /* NULL and an older sized prefix select the full engine. poisoned tail
        bytes must never override defaults when outside the advertised size. */
        mc_context* context = nullptr;
        mc_services services = MC_SERVICE_NONE;
        if (!TEST_CHECK(mc_context_create(nullptr, &context, nullptr) == MC_OK) ||
            !TEST_CHECK(mc_context_get_services(context, &services) == MC_OK && services == MC_SERVICE_ALL) ||
            !TEST_CHECK(mc_context_destroy(&context) == MC_OK))
        {
            mc_context_destroy(&context);
            return false;
        }
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.struct_size = offsetof(mc_context_options, services);
        options.services = UINT32_MAX;
        api::Context prefix(options);
        if (!TEST_CHECK(prefix.Services() == MC_SERVICE_ALL) || !TEST_CHECK(prefix.Close() == MC_OK)) {
            return false;
        }

        /* invalid combinations must fail before reserving process services. */
        options.struct_size = sizeof(options);
        if (!TEST_CHECK(mc_context_create(&options, &context, nullptr) == MC_ERROR_UNSUPPORTED && !context)) {
            return false;
        }
        options.services = MC_SERVICE_PLUGINS;
        options.flags = MC_CONTEXT_START_LOCAL;
        if (!TEST_CHECK(mc_context_create(&options, &context, nullptr) == MC_ERROR_UNSUPPORTED && !context)) {
            return false;
        }
        options.services = MC_SERVICE_NONE;
        options.flags = MC_CONTEXT_ENABLE_LOGGING;
        if (!TEST_CHECK(mc_context_create(&options, &context, nullptr) == MC_ERROR_UNSUPPORTED && !context)) {
            return false;
        }
        options.flags = 0;
        api::Context recovered(options);
        return TEST_CHECK(recovered.Services() == MC_SERVICE_NONE);
    }

    /* Inspect the private registry because its numeric identity is outside the public API.
    A repeated name must keep its origin, while different catalogs need
    distinct persisted IDs even when the settings file starts empty. */
    bool checkRegistry() {
        int localId = 0, remoteId = 0;
        for (unsigned session = 0; session < 2; ++session) {
            auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
            options.services = MC_SERVICE_ALL;
            api::Context context(options);
            const auto local = musik::core::library::DefaultLocalService();
            const auto remote = musik::core::library::DefaultRemoteService();
            if (!TEST_CHECK(local->Id() != remote->Id()) ||
                !TEST_CHECK(musik::core::library::DefaultLocalService() == local) ||
                !TEST_CHECK(musik::core::library::DefaultRemoteService() == remote))
            {
                return false;
            }
            if (session == 0) {
                localId = local->Id();
                remoteId = remote->Id();
            }
            else if (!TEST_CHECK(local->Id() == localId && remote->Id() == remoteId)) {
                return false;
            }
        }
        return true;
    }

    /* successful startup must finish restoring settings before a caller
    changes playback; dispatch must not silently overwrite that new command. */
    bool checkStartup() {
        const auto settings = Settings::ForComponent(prefs::components::Settings);
        const auto remote = static_cast<int>(LibraryService::Type::Remote);
        settings->SetInt(prefs::keys::LibraryType, remote);

        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_ALL;
        options.flags = MC_CONTEXT_START_LOCAL;
        api::Context context(options);
        if (!TEST_CHECK(context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL) ||
            !TEST_CHECK(settings->GetInt(prefs::keys::LibraryType, -1) == remote))
        {
            return false;
        }
        auto playback = context.GetPlayback();
        if (!TEST_CHECK(playback.Control(MC_PLAYBACK_SET_VOLUME, 0.375) == MC_OK) ||
            !TEST_CHECK(context.Dispatch() == MC_OK))
        {
            return false;
        }
        const auto state = playback.State();
        return TEST_CHECK(state && state->volume == 0.375);
    }

    /* workers can acquire, use and release playback while the host owns the context loop. */
    bool checkOwner() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_ALL;
        api::Context context(options);
        auto playback = context.GetPlayback();
        auto other = std::async(std::launch::async, [&] {
            mc_context* retained = context.Get();
            mc_playback* acquired = nullptr;
            mc_subscription* listener = nullptr;
            const bool correct = mc_context_dispatch(context.Get()) == MC_ERROR_WRONG_THREAD &&
                mc_context_shutdown(context.Get()) == MC_ERROR_WRONG_THREAD &&
                mc_context_destroy(&retained) == MC_ERROR_WRONG_THREAD && retained == context.Get() &&
                mc_context_get_playback(context.Get(), &acquired) == MC_OK && acquired &&
                context.ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL) == MC_OK &&
                mc_play_queue_register_listener(acquired, [](void*, const mc_play_queue_event*) {}, nullptr, &listener) == MC_OK &&
                mc_playback_control(acquired, MC_PLAYBACK_STOP, 0) == MC_OK &&
                context.SelectLibrary(MC_LIBRARY_LOCAL) == MC_OK && context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL;
            mc_unregister_listener(&listener);
            mc_playback_destroy(&acquired);
            return correct;
        });
        while (other.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) context.Dispatch();
        if (!TEST_CHECK(other.get()) || !TEST_CHECK(context.Close() == MC_OK)) return false;
        auto late = std::async(std::launch::async, [&] { return playback.Control(MC_PLAYBACK_STOP); });
        return TEST_CHECK(late.get() == MC_ERROR_NOT_FOUND);
    }
}
