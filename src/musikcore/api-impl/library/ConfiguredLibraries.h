#pragma once

#include <musikcore/library/Library.h>
#include <musikcore/library.h>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace musik { namespace core { namespace runtime { class IMessageQueue; } } }

namespace musik { namespace core { namespace library { namespace backend {
    inline constexpr char SqliteFactoryId[] = "org.musikcube.library.sqlite";
    inline constexpr char RemoteFactoryId[] = "org.musikcube.library.remote";

    struct LibraryConfiguration {
        std::string id;
        std::string displayName;
        std::string factoryId;
        /* factory-specific configuration document, owned by this record. */
        std::string settings;
    };

    class OpenLibraryInstance {
    public:
        virtual ~OpenLibraryInstance() = default;
        virtual mc_result OpenView(Library::Shared& view) = 0;
        virtual mc_remote_session* RemoteSession() { return nullptr; }
    };

    /* owned by the host dispatcher. factories and instances are called on its
    thread. each open instance is destroyed before its factory is released. */
    class ConfiguredLibraries {
    public:
        using Factory = std::function<mc_result(const LibraryConfiguration&, std::unique_ptr<OpenLibraryInstance>&)>;
        using Visitor = std::function<void(const std::string& id, const std::string& name, const std::string& factory)>;

        explicit ConfiguredLibraries(std::function<void(const std::string&)> beforeClose = {})
        : beforeClose(std::move(beforeClose)) {}

        mc_result RegisterFactory(std::string id, Factory factory);
        mc_result Configure(LibraryConfiguration configuration);
        void Enumerate(const Visitor& visitor) const;
        mc_result Open(const std::string& id, OpenLibraryInstance*& instance);
        mc_result OpenView(const std::string& id, Library::Shared& view);
        mc_result Select(const std::string& id, mc_context* context);
        mc_result Close(const std::string& id);

    private:
        struct Entry {
            LibraryConfiguration configuration;
            std::unique_ptr<OpenLibraryInstance> instance;
        };
        std::function<void(const std::string&)> beforeClose;
        std::map<std::string, Factory> factories;
        std::map<std::string, Entry> entries;
    };

    mc_result GetConfiguredLibraries(mc_context* context, ConfiguredLibraries*& libraries);
    mc_result RegisterSqliteFactory(ConfiguredLibraries& libraries, runtime::IMessageQueue& queue, bool allowIndexer = true);
    mc_result RegisterPluginLibraryFactories(ConfiguredLibraries& libraries);
    void DrainPluginLibraryRequests(mc_context& context) noexcept;
    mc_result RegisterRemoteFactory(ConfiguredLibraries& libraries);
} } } }
