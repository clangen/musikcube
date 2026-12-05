#include "ConfiguredLibraries.h"
#include <musikcore/common/Filesystem.h>
#include <musikcore/library/LibraryServices.h>
#include <musikcore/library/LocalLibraryService.h>
#include <nlohmann/json.hpp>
#include <filesystem>

namespace musik { namespace core { namespace library { namespace backend {
    namespace {
        class SqliteInstance final : public OpenLibraryInstance {
        public:
            SqliteInstance(std::shared_ptr<LocalLibraryService> local, std::string configuredId, bool ownsService)
            : local(std::move(local)), configuredId(std::move(configuredId)), ownsService(ownsService) {}

            ~SqliteInstance() override {
                if (this->ownsService) {
                    this->local->Close();
                }
            }

            mc_result OpenView(Library::Shared& view) override {
                view = std::make_shared<Library>(this->local, this->configuredId);
                return MC_OK;
            }

        private:
            std::shared_ptr<LocalLibraryService> local;
            std::string configuredId;
            bool ownsService;
        };

        bool readStrings(const nlohmann::json& settings, const char* key,
            std::optional<std::vector<std::string>>& output)
        {
            const auto value = settings.find(key);
            if (value == settings.end()) {
                return true;
            }
            if (!value->is_array()) {
                return false;
            }
            output.emplace();
            for (const auto& item : *value) {
                if (!item.is_string()) {
                    return false;
                }
                const auto& text = item.get_ref<const std::string&>();
                if (text.empty() || text.find('\0') != std::string::npos) {
                    return false;
                }
                output->push_back(text);
            }
            return true;
        }
    }

    mc_result RegisterSqliteFactory(ConfiguredLibraries& libraries, runtime::IMessageQueue& queue, bool allowIndexer) {
        const auto defaultLocal = DefaultLocalService();
        std::map<std::filesystem::path, std::weak_ptr<LocalLibraryService>> openDirectories;
        openDirectories.emplace(std::filesystem::weakly_canonical(sdk::fs::pathFromUtf8(defaultLocal->GetLibraryDirectory())),
            defaultLocal);
        return libraries.RegisterFactory(SqliteFactoryId,
            [&queue, allowIndexer, defaultLocal, openDirectories = std::move(openDirectories)]
            (const LibraryConfiguration& record, std::unique_ptr<OpenLibraryInstance>& output) mutable -> mc_result {
                const auto settings = record.settings.empty() ? nlohmann::json::object()
                    : nlohmann::json::parse(record.settings, nullptr, false);
                if (!settings.is_object()) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (record.id == "local" && settings.empty()) {
                    output = std::make_unique<SqliteInstance>(defaultLocal, record.id, false);
                    return MC_OK;
                }
                LocalLibraryConfiguration config;
                const auto directory = settings.find("directory");
                if (directory == settings.end() || !directory->is_string()) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                config.directory = directory->get<std::string>();
                if (config.directory.empty() || config.directory.find('\0') != std::string::npos ||
                    (settings.contains("enable_indexer") && !settings["enable_indexer"].is_boolean()) ||
                    !readStrings(settings, "scan_uris", config.scanUris) ||
                    !readStrings(settings, "enabled_source_plugins", config.enabledSourcePlugins))
                {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                config.enableIndexer = settings.value("enable_indexer", false);
                if (config.enableIndexer && !allowIndexer) {
                    return MC_ERROR_UNSUPPORTED;
                }
                try {
                    const auto path = std::filesystem::weakly_canonical(
                        std::filesystem::absolute(sdk::fs::pathFromUtf8(config.directory)));
                    const auto database = path / "musik.db";
                    for (auto it = openDirectories.begin(); it != openDirectories.end();) {
                        const auto other = it->second.lock();
                        if (!other || other->GetConnectionState() == LibraryService::ConnectionState::Disconnected) {
                            it = openDirectories.erase(it);
                            continue;
                        }
                        if (path == it->first || (std::filesystem::exists(database) &&
                            std::filesystem::equivalent(database, it->first / "musik.db"))) {
                            return MC_ERROR_BUSY;
                        }
                        ++it;
                    }
                    config.directory = sdk::fs::pathToUtf8(path);
                    auto local = LocalLibraryService::CreateConfigured(record.displayName, 0, queue, config);
                    local->ResumePendingMigrationScan();
                    openDirectories.emplace(path, local);
                    output = std::make_unique<SqliteInstance>(std::move(local), record.id, true);
                    return MC_OK;
                }
                catch (const std::runtime_error&) {
                    return MC_ERROR_IO;
                }
            });
    }
} } } }
