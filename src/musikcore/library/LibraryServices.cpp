#include "pch.hpp"
#include "LibraryServices.h"
#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/common/Contract.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/common/ServerSettings.h>
#include <musikcore/settings.h>

using namespace musik::core;

namespace {
    runtime::IMessageQueue* messageQueue = nullptr;
    LibraryService::Scope scope = LibraryService::Scope::Shared;
    std::shared_ptr<runtime::IMessageQueue> ownedQueue;
    std::shared_ptr<library::LocalLibraryService> localService;
    std::shared_ptr<library::RemoteLibraryService> remoteService;
    bool enableIndexer = true;
    bool connectRemote = true;

    struct LibraryLifetime {
        std::shared_ptr<runtime::IMessageQueue> queue;
        LibraryService::Shared library;
    };

    template<typename ServiceType> std::shared_ptr<ServiceType> retainQueue(
        std::shared_ptr<ServiceType> service, const std::shared_ptr<runtime::IMessageQueue>& queue)
    {
        if (!queue) {
            return service;
        }
        const auto lifetime = std::make_shared<LibraryLifetime>(LibraryLifetime {
            .queue = queue,
            .library = service,
        });
        return std::shared_ptr<ServiceType>(lifetime, service.get());
    }

    static library::RemoteLibraryService::ConnectionOptions remoteOptionsFromSettings() {
        using Remote = library::RemoteLibraryService;
        using namespace musik::core::prefs;
        const auto prefs = Settings::ForComponent(components::Settings);
        const auto port = [](const auto& settings, const std::string& key, unsigned short fallback) {
            const auto value = settings->GetInt(key, fallback);
            return value > 0 && value <= UINT16_MAX ? static_cast<unsigned short>(value) : fallback;
        };

        Remote::ConnectionOptions options;
        if (prefs->GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, false)) {
            const auto server = Settings::ForPlugin(serverprefs::PluginName);
            options.host = server->GetBool(serverprefs::UseIpv6, false) ? "localhost" : "127.0.0.1";
            options.password = server->GetString(serverprefs::Password, "");
            options.websocketPort = port(server, serverprefs::MetadataPort, serverprefs::DefaultMetadataPort);
            options.httpPort = port(server, serverprefs::AudioPort, serverprefs::DefaultAudioPort);
        }
        else {
            options.host = prefs->GetString(keys::RemoteLibraryHostname, "127.0.0.1");
            options.password = prefs->GetString(keys::RemoteLibraryPassword, "");
            options.websocketPort = port(prefs, keys::RemoteLibraryWssPort, Remote::DefaultWebSocketPort);
            options.httpPort = port(prefs, keys::RemoteLibraryHttpPort, Remote::DefaultHttpPort);
            options.websocketTls = prefs->GetBool(keys::RemoteLibraryWssTls, false);
            options.httpTls = prefs->GetBool(keys::RemoteLibraryHttpTls, false);
            options.httpTlsAllowUntrustedCertificate =
                prefs->GetBool(keys::RemoteLibraryHttpTlsAllowUntrustedCertificate, false);
            options.configured = prefs->GetBool(keys::RemoteLibraryViewed, false);
        }

        options.latencyTimeoutMs =
            prefs->GetInt(keys::RemoteLibraryLatencyTimeoutMs, Remote::Client::DefaultLatencyTimeoutMs);
        options.ignoreVersionMismatch = prefs->GetInt(keys::RemoteLibraryIgnoreVersionMismatch, false);
        if (prefs->GetBool(keys::RemoteLibraryTranscoderEnabled)) {
            options.transcoderBitrate = prefs->GetInt(keys::RemoteLibraryTranscoderBitrate);
            options.transcoderFormat = prefs->GetString(keys::RemoteLibraryTranscoderFormat);
        }
        return options;
    }

    void openDefaults() {
        if (localService && remoteService) {
            return;
        }
        musik::contract::Assert(messageQueue, "initialize library services before opening a library");
        const auto settings = Settings::ForComponent(prefs::components::Settings);
        const auto localId = std::max(1, settings->GetInt("DefaultLocalLibraryId", 1));
        const int remoteDefault = localId == 2 ? 1 : 2;
        int remoteId = settings->GetInt("DefaultRemoteLibraryId", remoteDefault);
        if (remoteId <= 0 || remoteId == localId) {
            remoteId = remoteDefault;
        }
        auto local = library::LocalLibraryService::OpenConfigured(localId, *messageQueue, scope, enableIndexer);
        auto remote = std::make_shared<library::RemoteLibraryService>(
            "default-remote-library", remoteId, messageQueue, scope, remoteOptionsFromSettings);
        localService = retainQueue(std::move(local), ownedQueue);
        remoteService = retainQueue(std::move(remote), ownedQueue);
        if (connectRemote) {
            remoteService->Connect();
        }
    }
}

void musik::core::library::Initialize(runtime::IMessageQueue& queue) {
    ::enableIndexer = true;
    ::connectRemote = true;
    ::messageQueue = &queue;
    ::scope = LibraryService::Scope::Shared;
}

void musik::core::library::Initialize(
    std::shared_ptr<runtime::IMessageQueue> queue, LibraryService::Scope scope,
    bool enableIndexer, bool connectRemote)
{
    ::scope = scope;
    ::enableIndexer = enableIndexer;
    ::connectRemote = connectRemote;
    ownedQueue = std::move(queue);
    messageQueue = ownedQueue.get();
}

void musik::core::library::Shutdown() {
    if (localService) {
        localService->Close();
    }
    if (remoteService) {
        remoteService->Close();
    }
    localService.reset();
    remoteService.reset();
    ownedQueue.reset();
    messageQueue = nullptr;
    enableIndexer = true;
    connectRemote = true;
}

std::shared_ptr<library::LocalLibraryService> musik::core::library::DefaultLocalService() {
    openDefaults();
    return localService;
}

std::shared_ptr<library::RemoteLibraryService> musik::core::library::DefaultRemoteService() {
    openDefaults();
    return remoteService;
}

LibraryService::Shared musik::core::library::DefaultService(LibraryService::Type type) {
    return type == LibraryService::Type::Local ? LibraryService::Shared(DefaultLocalService()) : DefaultRemoteService();
}
