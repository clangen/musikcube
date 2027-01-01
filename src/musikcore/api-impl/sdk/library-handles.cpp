#include "library-handles.h"
#include "context-internal.h"
#include "../common/error.h"
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/RemoteLibraryService.h>

using musik::core::LibraryService;

musik::core::library::Library::Shared musik::core::ffi::CreateLibrary(
    const LibraryService::Shared& selected) {
    if (const auto local = std::dynamic_pointer_cast<library::LocalLibraryService>(selected)) {
        return std::make_shared<library::Library>(local);
    }
    if (const auto remote = std::dynamic_pointer_cast<library::RemoteLibraryService>(selected)) {
        const auto info = remote->WebSocketClient().GetConnectionInfo();
        if (info.state == net::WebSocketClient::State::Connected) {
            return std::make_shared<library::Library>(
                remote, info.libraryVersion, info.libraryUuid, info.playlistEvents);
        }
    }
    return {};
}

mc_result musik::core::ffi::OpenWritableLibrary(
    mc_context& context, const char* directory, mc_library_access access, mc_library** out)
{
    try {
        auto handle = std::make_unique<mc_library>();
        handle->instance = context.localLibraries.Open(directory, access);
        if (context.services & MC_SERVICE_PLAYBACK) {
            context.managed->RestorePlaybackSource(handle->instance);
        }
        *out = handle.release();
        return MC_OK;
    }
    catch (const std::system_error& error) {
        if (error.code() == std::errc::no_such_file_or_directory) {
            return MC_ERROR_NOT_FOUND;
        }
        if (error.code() == std::errc::not_supported) {
            return MC_ERROR_UNSUPPORTED;
        }
        return error.code() == std::errc::device_or_resource_busy ? MC_ERROR_BUSY : MC_ERROR_IO;
    }
}

mc_result musik::core::ffi::OpenLibraryHandle(const LibraryService::Shared& library, mc_library** out) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!library || !out || *out) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        auto instance = CreateLibrary(library);
        if (!instance) {
            return MC_ERROR_IO;
        }
        *out = new mc_library { std::move(instance) };
        return MC_OK;
    });
}

musik::core::ffi::LibraryStatus musik::core::ffi::CaptureLibraryStatus(const LibraryService::Shared& selected) {
    LibraryStatus status;
    using ConnectionState = LibraryService::ConnectionState;
    status.kind = selected->GetType() == LibraryService::Type::Local ? MC_LIBRARY_LOCAL : MC_LIBRARY_REMOTE;
    switch (selected->GetConnectionState()) {
        case ConnectionState::Disconnected:
            status.state = MC_LIBRARY_DISCONNECTED;
            break;
        case ConnectionState::Connecting:
            status.state = MC_LIBRARY_CONNECTING;
            break;
        case ConnectionState::Connected:
            status.state = MC_LIBRARY_CONNECTED;
            break;
        case ConnectionState::AuthenticationFailure:
            status.state = MC_LIBRARY_AUTHENTICATION_FAILED;
            break;
    }
    if (const auto remote = std::dynamic_pointer_cast<library::RemoteLibraryService>(selected)) {
        const auto& socket = remote->WebSocketClient();
        status.endpoint = socket.Uri();
        status.serverVersion = socket.LastServerVersion();
        using Error = net::WebSocketClient::ConnectionError;
        switch (socket.LastConnectionError()) {
            case Error::None:
                break;
            case Error::ClosedByServer:
                status.error = MC_LIBRARY_CONNECTION_CLOSED;
                break;
            case Error::ConnectionFailed:
                status.error = MC_LIBRARY_CONNECTION_FAILED;
                break;
            case Error::InvalidPassword:
                status.error = MC_LIBRARY_CONNECTION_INVALID_PASSWORD;
                break;
            case Error::IncompatibleVersion:
                status.error = MC_LIBRARY_CONNECTION_INCOMPATIBLE_VERSION;
                break;
        }
    }

    return status;
}
