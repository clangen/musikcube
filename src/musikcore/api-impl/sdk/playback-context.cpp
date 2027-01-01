#include "context-internal.h"

mc_result MC_CALL mc_player_create(mc_context* context, mc_player** out_player) {
    if (!context || !out_player || *out_player) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](auto& services) {
        return services.CreatePlayer(out_player);
    });
}

mc_result musik::core::ffi::create_media_stream(mc_context* context, const char* uri,
    mc_media_open_flags flags, mc_media_stream** output, mc_error** error)
{
    return context->CallOnContextThread([&](auto& services) {
        return services.CreateMediaStream(uri, flags, output, error);
    });
}


mc_result MC_CALL mc_context_configure_playback_destination(
    mc_context* context, mc_playback_destination destination, const mc_library* server_library)
{
    using musik::core::LibraryService;
    if (!context || (destination != MC_PLAYBACK_DESTINATION_LOCAL && destination != MC_PLAYBACK_DESTINATION_REMOTE) ||
        (server_library && (destination != MC_PLAYBACK_DESTINATION_REMOTE ||
            server_library->instance->Kind() != LibraryService::Type::Remote || !server_library->instance->Service() ||
            !server_library->instance->BelongsTo(*context->mainDispatcher))))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->mainDispatcher->Call([&]() -> mc_result {
#ifdef MUSIKCORE_ABI_TEST_WITHOUT_MANAGED_SERVICES
        return MC_ERROR_UNSUPPORTED;
#else
        const auto library = server_library ? server_library->instance : musik::core::ffi::context_library(*context);
        if (!context->managed) {
            if (destination == MC_PLAYBACK_DESTINATION_LOCAL || !library || library->Kind() != LibraryService::Type::Remote) {
                return MC_ERROR_UNSUPPORTED;
            }
            /* a remote controller needs the host queue without starting a local engine. */
            auto controller = std::make_unique<musik::core::ffi::ContextManagedServices>(*context);
            controller->Start(0, nullptr, nullptr);
            context->managed = std::move(controller);
        }
        return context->managed->ConfigurePlaybackDestination(destination, library);
#endif
    });
}

mc_result MC_CALL mc_context_get_playback(const mc_context* context, mc_playback** out_playback) {
    if (!context || !out_playback || *out_playback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](auto& services) {
        return services.OpenPlayback(out_playback);
    });
}
