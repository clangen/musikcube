#pragma once

#include "LocalLibraryService.h"
#include "RemoteLibraryService.h"

namespace musik { namespace core { namespace library {
    /* process-owned default catalogs. initialize before opening either service;
    shutdown closes workers before releasing the process's ownership. retained
    library handles keep their closed service and message queue alive. */
    void Initialize(runtime::IMessageQueue& queue);

    void Initialize(
        std::shared_ptr<runtime::IMessageQueue> queue, bool enableIndexer = true, bool connectRemote = true);

    void Shutdown();

    std::shared_ptr<LocalLibraryService> DefaultLocalService();

    std::shared_ptr<RemoteLibraryService> DefaultRemoteService();

    LibraryService::Shared DefaultService(LibraryService::Type type);
} } }