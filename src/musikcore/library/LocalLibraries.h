#pragma once

#include <musikcore/library.h>
#include <musikcore/runtime/Dispatcher.h>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace musik { namespace core { namespace library {
    class Library;
    class LocalLibraryService;

    /* a context keeps one writer per database. each open gets its own view
    so changing the source selection on one handle leaves the others alone. */
    class LocalLibraries final {
    public:
        LocalLibraries(std::shared_ptr<runtime::Dispatcher> owner, bool enableIndexer)
        : owner(std::move(owner))
        , enableIndexer(enableIndexer) {}

        std::shared_ptr<LocalLibraryService> OpenDefault();
        std::shared_ptr<const Library> Open(const char* directory, mc_library_access access);
        void Shutdown(const LocalLibraryService* defaultLocal);

    private:
        std::mutex mutex;
        std::shared_ptr<runtime::Dispatcher> owner;
        const bool enableIndexer;
        std::vector<std::shared_ptr<LocalLibraryService>> writers;
    };
} } }
