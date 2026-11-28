#include "library-track-reads.h"
#include "library-view.h"
#include "request.h"
#include "../common/error.h"
#include <musikcore/library/LocalLibraryBackend.h>
#include <musikcore/library/RemoteLibraryBackend.h>

using musik::core::LibraryBackend;

namespace musik { namespace core { namespace library {
    LibraryView::LibraryView(const std::shared_ptr<LocalLibraryBackend>& local)
    : locator(local->GetLibraryDirectory())
    , kind(MC_LIBRARY_LOCAL)
    , backend(local)
    , reader(ffi::detail::OpenOrderedTrackReader(local)) {}

    LibraryView::LibraryView(const std::shared_ptr<RemoteLibraryBackend>& remote, uint64_t generation)
    : kind(MC_LIBRARY_REMOTE)
    , backend(remote)
    , generation(generation) {}

    bool LibraryView::Matches(const LibraryBackend* selected) const {
        if (!selected || selected != this->backend.get()) {
            return false;
        }
        return this->kind == MC_LIBRARY_LOCAL ||
            std::static_pointer_cast<RemoteLibraryBackend>(this->backend)->WebSocketClient().ConnectionGeneration() ==
            this->generation;
    }

} } }

musik::core::library::LibraryView::Shared musik::core::ffi::CreateLibraryView(
    const LibraryBackend::Shared& selected) {
    if (const auto local = std::dynamic_pointer_cast<library::LocalLibraryBackend>(selected)) {
        return std::make_shared<library::LibraryView>(local);
    }
    if (const auto remote = std::dynamic_pointer_cast<library::RemoteLibraryBackend>(selected)) {
        const auto generation = remote->WebSocketClient().ConnectionGeneration();
        if (generation) {
            return std::make_shared<library::LibraryView>(remote, generation);
        }
    }
    return {};
}

mc_result musik::core::ffi::OpenLibraryHandle(const LibraryBackend::Shared& library, mc_library** out) {
    return exception_barrier(nullptr, [&]() -> mc_result {
        if (!library || !out || *out) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        auto instance = CreateLibraryView(library);
        if (!instance) {
            return MC_ERROR_IO;
        }
        *out = new mc_library { std::move(instance) };
        return MC_OK;
    });
}

musik::core::ffi::LibraryStatus musik::core::ffi::CaptureLibraryStatus(const LibraryBackend::Shared& selected) {
    LibraryStatus status;
    using ConnectionState = LibraryBackend::ConnectionState;
    status.kind = selected->GetType() == LibraryBackend::Type::Local ? MC_LIBRARY_LOCAL : MC_LIBRARY_REMOTE;
    status.configured = selected->IsConfigured();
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
    if (const auto remote = std::dynamic_pointer_cast<library::RemoteLibraryBackend>(selected)) {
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
