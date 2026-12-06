#include "Analyzer.h"
#include "MetadataWriter.h"
#include "PluginRuntime.h"
#include <musikcore/audio/Buffer.h>
#include <musikcore/common/Contract.h>
#include <musikcore/debug.h>
#include <musikcore/library/IndexerTrackMetadata.h>
#include <musikcore/support/Common.h>

namespace musik { namespace core { namespace plugin {
    Analyzer::Analyzer(const std::string& pluginName, mc_plugin_services services)
    : dataDirectory(GetDataDirectory())
    , settings(SettingsService(pluginName))
    , services(services) {
        this->services.data_directory = { this->dataDirectory.data(), this->dataDirectory.size() };
        this->services.settings = &this->settings;
        this->services.media = &Media();
    }

    Analyzer::~Analyzer() {
        if (this->instance) {
            this->api->destroy(this->instance);
        }
    }

    std::vector<std::unique_ptr<Analyzer>> Analyzer::CreateAll() {
        std::vector<std::unique_ptr<Analyzer>> analyzers;
        for (const auto& info : ListPlugins()) {
            const auto factory = FindAnalyzerFactory(info.id);
            if (!info.enabled || !factory) {
                continue;
            }
            auto analyzer = std::unique_ptr<Analyzer>(new Analyzer(info.name, factory.Services()));
            const auto status = factory.Invoke([&](const mc_analyzer_factory& table) {
                analyzer->api = table.instance_api;
                return table.create(table.context, &analyzer->services, &analyzer->instance, nullptr);
            });
            if (status != MC_OK) {
                musik::contract::Assert(!analyzer->instance, "failed analyzer factory returned an instance");
                musik::debug::error("Indexer", "could not create analyzer " + info.name +
                    " (" + std::to_string(status) + ")");
                return {};
            }
            musik::contract::Assert(analyzer->instance, "analyzer factory returned no instance");
            analyzers.push_back(std::move(analyzer));
        }
        return analyzers;
    }

    bool Analyzer::Begin(mc_indexer_track_metadata& track) {
        const auto writer = CreateMetadataWriter(track);
        return this->api->begin(this->instance, &writer, nullptr) == MC_OK;
    }

    bool Analyzer::Process(const audio::Buffer& buffer, mc_indexer_track_metadata& track) {
        const auto writer = CreateMetadataWriter(track);
        const mc_pcm_view pcm {
            .struct_size = sizeof(mc_pcm_view),
            .data = buffer.BufferPointer(),
            .frame_count = static_cast<size_t>(buffer.Samples() / buffer.Channels()),
            .format = {
                .struct_size = sizeof(mc_audio_format),
                .sample_rate = static_cast<uint32_t>(buffer.SampleRate()),
                .channels = static_cast<uint32_t>(buffer.Channels()),
                .channel_layout = 0,
            },
        };
        return this->api->process(this->instance, &pcm, &writer, nullptr) == MC_OK;
    }

    bool Analyzer::Finish(mc_indexer_track_metadata& track, bool commit) {
        const auto writer = CreateMetadataWriter(track);
        return this->api->finish(this->instance, &writer, commit, nullptr) == MC_OK;
    }
} } }
