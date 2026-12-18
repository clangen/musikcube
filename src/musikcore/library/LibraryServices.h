#pragma once

#include "LocalLibraryService.h"
#include "RemoteLibraryService.h"

namespace musik { namespace core { namespace library {
    /* process-owned default catalogs. initialize before opening either service;
    shutdown closes workers before releasing the process's ownership. retained
    library handles keep their closed service and message queue alive. */
    void Initialize(runtime::IMessageQueue& queue);

    void Initialize(
        std::shared_ptr<runtime::IMessageQueue> queue, LibraryService::Scope scope,
        bool enableIndexer, bool connectRemote);

    void Shutdown();

    LibraryService::Shared OpenLocalLibrary(const char* directory, const std::shared_ptr<runtime::IMessageQueue>& queue);

    std::shared_ptr<LocalLibraryService> DefaultLocalService();

    std::shared_ptr<RemoteLibraryService> DefaultRemoteService();

    LibraryService::Shared DefaultService(LibraryService::Type type);
} } }