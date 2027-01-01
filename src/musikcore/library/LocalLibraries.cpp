#include "pch.hpp"
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/LocalLibraries.h>
#include <musikcore/library/Library.h>
#include <musikcore/common/Contract.h>
#include <algorithm>
#include <system_error>

using namespace musik::core;

library::LocalLibraryService::Shared library::LocalLibraries::OpenDefault() {
    musik::contract::Assert(this->owner && this->writers.empty(),
        "the default local library must be the first writer on its context queue");
    auto local = LocalLibraryService::OpenConfigured(this->owner, LibraryService::Scope::Context, this->enableIndexer);
    this->writers.push_back(local);
    return local;
}

library::Library::Shared library::LocalLibraries::Open(const char* directory, mc_library_access access) {
    /* a context without managed services can open libraries before binding
    a dispatcher. serialize those opens with each other and shutdown. */
    std::lock_guard lock(this->mutex);
    if (!this->owner) {
        throw std::system_error(std::make_error_code(std::errc::device_or_resource_busy), "Context has stopped");
    }
    auto local = LocalLibraryService::Open(directory, access, this->owner, this->enableIndexer, this->writers);
    if (std::find(this->writers.begin(), this->writers.end(), local) != this->writers.end()) {
        return std::make_shared<Library>(local);
    }

    auto view = std::make_shared<Library>(local);
    local->ResumePendingMigrationScan();
    this->writers.push_back(std::move(local));
    return view;
}

void library::LocalLibraries::Shutdown(const LocalLibraryService* defaultLocal) {
    decltype(this->writers) closing;
    {
        std::lock_guard lock(this->mutex);
        this->owner.reset();
        closing.swap(this->writers);
    }
    for (const auto& writer : closing) {
        /* the default local library stays available until plugins have stopped. */
        if (writer.get() != defaultLocal) {
            writer->Close();
        }
    }
}
