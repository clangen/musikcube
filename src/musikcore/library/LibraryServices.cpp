#include "pch.hpp"
#include "LibraryServices.h"
#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/common/Contract.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/common/ServerSettings.h>
#include <musikcore/settings.h>
#include <limits>
#include <stdexcept>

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

    int identifierFor(const std::string& name, int reservedId) {
        const auto settings = Settings::ForComponent(prefs::components::Libraries);
        std::vector<std::string> names;
        settings->GetKeys(names);
        int existing = 0, maximum = 0;
        for (const auto& key : names) {
            const int id = settings->GetInt(key);
            maximum = std::max(maximum, id);
            if (key == name) {
                existing = id;
            }
        }
        if (existing > 0 && existing != reservedId) {
            return existing;
        }
        if (maximum == std::numeric_limits<int>::max()) {
            throw std::overflow_error("library identifiers exhausted");
        }
        settings->SetInt(name, ++maximum);
        return maximum;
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
        musik::contract::Assert(messageQueue, "initialize library services before opening a catalog");
        auto local = std::static_pointer_cast<library::LocalLibraryService>(library::LocalLibraryService::Create(
            "default-local-library", identifierFor("default-local-library", 0), messageQueue, scope, enableIndexer));
        auto remote = std::make_shared<library::RemoteLibraryService>("default-remote-library",
            identifierFor("default-remote-library", local->Id()), messageQueue, scope, remoteOptionsFromSettings, true);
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

LibraryService::Shared musik::core::library::OpenLocalLibrary(
    const char* directory, const std::shared_ptr<runtime::IMessageQueue>& queue)
{
    auto writer = LocalLibraryService::Create(directory, 0, queue.get(), LibraryService::Scope::Context, false, directory);
    return retainQueue(std::move(writer), queue);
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
