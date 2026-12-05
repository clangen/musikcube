#pragma once

#include <musikcore/api-impl/plugin/PluginRegistry.h>
#include <musikcore/plugin/indexer.h>
#include <string>

namespace musik { namespace core { class Indexer; class Settings; } }

namespace musik { namespace core { namespace plugin {

    /* owns a C indexer source while the indexer worker and cancellation thread use it. */
    class IndexerSource final {
    public:
        MUSIK_DELETE_COPY_AND_MOVE(IndexerSource);

        IndexerSource(ffi::PluginRegistry::Capability<mc_indexer_source_factory> factory,
            const std::string& pluginId, const std::string& name, Indexer& indexer, const std::string& catalogDirectory);
        ~IndexerSource();

        void OnBeforeScan();
        void OnAfterScan();
        mc_indexer_scan_decision Scan(Indexer* writer, const char** paths, unsigned count);
        void ScanTrack(Indexer* writer, const char* externalId, int64_t lastModified);
        bool NeedsTrackScan();
        void Interrupt();
        bool HasStableIds();
        int SourceId();
        const std::string& Label() const { return this->label; }
        bool Failed() const;
        void Abort();

    private:
        void DestroyInstance() noexcept;

        ffi::PluginRegistry::Capability<mc_indexer_source_factory> factory;
        Indexer& indexer;
        std::shared_ptr<Settings> settingStore;
        mc_plugin_settings_service settings;
        mc_plugin_services services;
        mc_plugin_indexer_service sourceHost;
        std::string dataDirectory;
        std::string pluginId;
        std::string sourceKey;
        std::string label;
        void* instance { nullptr };
        int sourceId { 0 };
        bool stableIds { false };
        bool validateTracks { false };
        bool failed { false };
        mc_indexer_scan_decision decision { MC_INDEXER_SCAN_ROLLBACK };
    };

} } }
