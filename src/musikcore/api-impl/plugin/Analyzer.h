#pragma once

#include <musikcore/plugin/analyzer.h>
#include <memory>
#include <string>
#include <vector>

struct mc_indexer_track_metadata;
namespace musik::core::audio { class Buffer; }

namespace musik { namespace core { namespace plugin {
    /* owns one analyzer and the host services it can use through destruction. */
    class Analyzer final {
    public:
        static std::vector<std::unique_ptr<Analyzer>> CreateAll();
        ~Analyzer();
        Analyzer(const Analyzer&) = delete;
        Analyzer& operator=(const Analyzer&) = delete;

        bool Begin(mc_indexer_track_metadata& track);
        bool Process(const audio::Buffer& buffer, mc_indexer_track_metadata& track);
        bool Finish(mc_indexer_track_metadata& track, bool commit);

    private:
        explicit Analyzer(const std::string& pluginName);

        const std::string dataDirectory;
        mc_plugin_settings_service settings;
        mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
        const mc_analyzer_vtable* api = nullptr;
        void* instance = nullptr;
    };
} } }
