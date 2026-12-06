#include "IndexerSource.h"

#include "IndexerWriterScope.h"
#include "PluginRuntime.h"
#include <musikcore/library/Indexer.h>
#include <musikcore/library/IndexerSourceId.h>
#include <musikcore/common/Contract.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/common/primitives.h>
#include <musikcore/support/Common.h>
#include <utf8.h>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace musik { namespace core { namespace plugin {

    IndexerSource::IndexerSource(ffi::PluginRegistry::Capability<mc_indexer_source_factory> factory,
        const std::string& pluginId, const std::string& name, Indexer& indexer)
    : factory(std::move(factory))
    , indexer(indexer)
    , settings(SettingsService(name))
    , services(this->factory.Services())
    , sourceHost MC_PLUGIN_INDEXER_SERVICE_DEFAULT
    , dataDirectory(GetDataDirectory())
    , pluginId(pluginId) {
        /* the source may retain these services until its instance is destroyed. */
        this->services.settings = &this->settings;
        this->services.data_directory = { this->dataDirectory.data(), this->dataDirectory.size() };
        this->services.media = &Media();

        /* let the source request a rescan when its external data changes. */
        this->sourceHost.context = this;
        this->sourceHost.request_rescan = [](void* context) -> mc_result {
            return ffi::exception_barrier(nullptr, [&] {
                auto& self = *static_cast<IndexerSource*>(context);
                return self.indexer.ScheduleRescan(&self) ? MC_OK : MC_ERROR_CANCELLED;
            });
        };

        this->services.indexer = &this->sourceHost;

        mc_result result = MC_ERROR_INTERNAL;
        try {
            result = this->factory.Invoke([&](const auto& table) -> mc_result {
                const auto status = table.create(table.context, &this->services, &this->instance, nullptr);
                if (status != MC_OK) {
                    musik::contract::Assert(!this->instance, "failed indexer source factory returned an instance");
                    return status;
                }
                musik::contract::Assert(this->instance, "indexer source factory returned no instance");

                /* validate the source's identity before using it to identify saved tracks. */
                mc_indexer_source_info info = MC_INDEXER_SOURCE_INFO_DEFAULT;
                const auto inspected = table.instance_api->get_info(this->instance, &info);
                if (inspected != MC_OK || info.struct_size < sizeof(info) ||
                    info.source_key.length > MC_PLUGIN_METADATA_MAX_BYTES || !ffi::valid_text(info.source_key, false) ||
                    !utf8::is_valid(info.source_key.data, info.source_key.data + info.source_key.length) ||
                    info.stable_ids > 1 || info.validate_existing_tracks > 1 ||
                    info.display_name.length > MC_PLUGIN_METADATA_MAX_BYTES ||
                    !ffi::valid_text(info.display_name, false) ||
                    !utf8::is_valid(info.display_name.data, info.display_name.data + info.display_name.length))
                {
                    return MC_ERROR_PLUGIN;
                }

                this->sourceKey.assign(info.source_key.data, info.source_key.length);
                this->label.assign(info.display_name.data, info.display_name.length);
                this->sourceId = library::IndexerSourceId(this->pluginId, this->sourceKey);
                this->stableIds = info.stable_ids != 0;
                this->validateTracks = info.validate_existing_tracks != 0;
                return MC_OK;
            });
        }
        catch (...) {
            /* construction failed after the plugin created an instance. */
            this->DestroyInstance();
            throw;
        }

        if (result != MC_OK) {
            this->DestroyInstance();
            throw std::runtime_error("failed to create indexer source");
        }
    }

    IndexerSource::~IndexerSource() {
        this->DestroyInstance();
    }

    void IndexerSource::DestroyInstance() noexcept {
        if (this->instance) {
            try {
                this->factory.Invoke([&](const auto& table) {
                    table.instance_api->destroy(this->instance);
                    return MC_OK;
                });
                this->instance = nullptr;
            }
            catch (...) {
                musik::contract::Assert(false, "indexer source destruction failed");
            }
        }
    }

    void IndexerSource::OnBeforeScan() {
        this->failed = false;
        this->decision = MC_INDEXER_SCAN_ROLLBACK;
        this->failed = this->factory.Invoke([&](const auto& table) {
            return table.instance_api->begin_scan(this->instance, nullptr);
        }) != MC_OK;
    }

    void IndexerSource::OnAfterScan() {
        const auto result = this->factory.Invoke([&](const auto& table) {
            return table.instance_api->end_scan(this->instance, this->failed ? MC_INDEXER_SCAN_ROLLBACK : this->decision, nullptr);
        });
        this->failed = this->failed || result != MC_OK;
    }

    mc_indexer_scan_decision IndexerSource::Scan(const char** paths, unsigned count) {
        if (this->failed) {
            return MC_INDEXER_SCAN_ROLLBACK;
        }
        std::vector<mc_string_view> views;
        views.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            views.push_back({ paths[i], std::strlen(paths[i]) });
        }
        IndexerWriterScope scope(this->indexer, *this);
        const auto table = scope.Table();
        const auto result = this->factory.Invoke([&](const auto& factory) {
            return factory.instance_api->scan(this->instance, views.data(), views.size(), &table, &this->decision, nullptr);
        });
        this->failed = result != MC_OK || scope.Failed() || this->decision != MC_INDEXER_SCAN_COMMIT;
        return this->failed ? MC_INDEXER_SCAN_ROLLBACK : MC_INDEXER_SCAN_COMMIT;
    }

    void IndexerSource::ScanTrack(const char* id, int64_t lastModified) {
        if (this->failed) {
            return;
        }
        IndexerWriterScope scope(this->indexer, *this);
        const auto table = scope.Table();
        this->failed = this->factory.Invoke([&](const auto& factory) {
            return factory.instance_api->validate_track(this->instance, { id, std::strlen(id) }, lastModified, &table, nullptr);
        }) != MC_OK || scope.Failed();
    }

    bool IndexerSource::NeedsTrackScan() { return this->validateTracks; }
    void IndexerSource::Interrupt() {
        this->factory.Invoke([&](const auto& table) {
            table.instance_api->interrupt(this->instance);
            return MC_OK;
        });
    }
    bool IndexerSource::HasStableIds() { return this->stableIds; }
    int IndexerSource::SourceId() { return this->sourceId; }
    bool IndexerSource::Failed() const { return this->failed; }
    void IndexerSource::Abort() { this->failed = true; }

} } }
