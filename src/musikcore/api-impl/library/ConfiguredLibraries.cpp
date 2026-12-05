#include "ConfiguredLibraries.h"
#include <musikcore/api-impl/sdk/library-handles.h>

namespace musik { namespace core { namespace library { namespace backend {
    mc_result ConfiguredLibraries::RegisterFactory(std::string id, Factory factory) {
        if (id.empty() || !factory) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return this->factories.try_emplace(std::move(id), std::move(factory)).second ? MC_OK : MC_ERROR_BUSY;
    }

    mc_result ConfiguredLibraries::Configure(LibraryConfiguration configuration) {
        if (configuration.id.empty() || configuration.displayName.empty() || configuration.factoryId.empty()) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!this->factories.count(configuration.factoryId)) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto key = configuration.id;
        return this->entries.try_emplace(key, Entry { std::move(configuration), {} }).second ? MC_OK : MC_ERROR_BUSY;
    }

    void ConfiguredLibraries::Enumerate(const Visitor& visitor) const {
        for (const auto& entry : this->entries) {
            const auto& config = entry.second.configuration;
            visitor(config.id, config.displayName, config.factoryId);
        }
    }

    mc_result ConfiguredLibraries::Open(const std::string& id, OpenLibraryInstance*& instance) {
        instance = nullptr;
        const auto found = this->entries.find(id);
        if (found == this->entries.end()) {
            return MC_ERROR_NOT_FOUND;
        }
        auto& entry = found->second;
        if (!entry.instance) {
            std::unique_ptr<OpenLibraryInstance> opened;
            const auto status = this->factories.at(entry.configuration.factoryId)(entry.configuration, opened);
            if (status != MC_OK) {
                return status;
            }
            if (!opened) {
                return MC_ERROR_PLUGIN;
            }
            entry.instance = std::move(opened);
        }
        instance = entry.instance.get();
        return MC_OK;
    }

    mc_result ConfiguredLibraries::OpenView(const std::string& id, Library::Shared& view) {
        OpenLibraryInstance* instance = nullptr;
        const auto status = this->Open(id, instance);
        if (status != MC_OK) {
            return status;
        }
        Library::Shared opened;
        const auto result = instance->OpenView(opened);
        if (result != MC_OK) {
            return result;
        }
        if (!opened || opened->ConfiguredId() != id) {
            return MC_ERROR_PLUGIN;
        }
        view = std::move(opened);
        return MC_OK;
    }

    mc_result ConfiguredLibraries::Select(const std::string& id, mc_context* context) {
        if (!context) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        Library::Shared view;
        const auto status = this->OpenView(id, view);
        if (status != MC_OK) {
            return status;
        }
        const mc_library handle { std::move(view) };
        return mc_context_set_library(context, &handle);
    }

    mc_result ConfiguredLibraries::Close(const std::string& id) {
        const auto found = this->entries.find(id);
        if (found == this->entries.end()) {
            return MC_ERROR_NOT_FOUND;
        }
        if (found->second.instance && this->beforeClose) {
            this->beforeClose(id);
        }
        found->second.instance.reset();
        return MC_OK;
    }
} } } }
