#include "context-internal.h"

mc_result MC_CALL mc_player_create(mc_context* context, mc_player** out_player) {
    if (!context || !out_player || *out_player) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](auto& runtime) {
        return runtime.CreatePlayer(out_player);
    });
}

mc_result musik::core::ffi::create_media_stream(mc_context* context, mc_string_view uri,
    mc_media_open_flags flags, mc_media_stream** output, mc_error** error)
{
    return context->CallOnContextThread([&](auto& runtime) {
        return runtime.CreateMediaStream(uri, flags, output, error);
    });
}


mc_result MC_CALL mc_context_configure_playback_destination(
    mc_context* context, mc_playback_destination destination, const mc_library* server_library)
{
    using musik::core::LibraryService;
    if (!context || (destination != MC_PLAYBACK_DESTINATION_LOCAL && destination != MC_PLAYBACK_DESTINATION_REMOTE) ||
        (server_library && (destination != MC_PLAYBACK_DESTINATION_REMOTE ||
            server_library->instance->Kind() != LibraryService::Type::Remote || !server_library->instance->Service())))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->mainDispatcher->Call([&]() -> mc_result {
        const auto library = server_library ? server_library->instance : musik::core::ffi::context_library(*context);
        if (!context->runtime) {
            if (destination == MC_PLAYBACK_DESTINATION_LOCAL || !library || library->Kind() != LibraryService::Type::Remote) {
                return MC_ERROR_UNSUPPORTED;
            }
            auto controller = musik::core::ffi::make_context_runtime();
            if (!controller) {
                return MC_ERROR_UNSUPPORTED;
            }
            controller->Start(*context, {}, MC_SERVICE_NONE, 0, nullptr, nullptr);
            context->runtime = std::move(controller);
        }
        return context->runtime->ConfigurePlaybackDestination(destination, library);
    });
}

mc_result MC_CALL mc_context_get_playback(const mc_context* context, mc_playback** out_playback) {
    if (!context || !out_playback || *out_playback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return context->CallOnContextThread([&](auto& runtime) {
        return runtime.OpenPlayback(out_playback);
    });
}
