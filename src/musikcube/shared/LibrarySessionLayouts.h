#pragma once

#include <musikcore/common/SettingsFile.h>
#include <musikcore/paths.hpp>
#include <nlohmann/json.hpp>

namespace musik { namespace cube { namespace layouts {
    using Json = nlohmann::json;
    namespace files = core::settings_file;

    inline std::filesystem::path path() {
        return files::Directory(core::api::ReadPath(MC_PATH_DATA)) / "library-session-layouts.json";
    }

    inline Json readDocument(const std::filesystem::path& file) {
        if (!std::filesystem::exists(file)) {
            return Json::object();
        }
        auto document = Json::parse(files::Read(file));
        if (!document.is_object()) {
            throw std::invalid_argument("invalid library session layouts");
        }
        return document;
    }

    inline Json Read(const char* frontend, int32_t id, const std::string& uuid) {
        const auto document = readDocument(path());
        const auto app = document.find(frontend);
        if (app == document.end()) {
            return Json::object();
        }
        const auto library = app->find(std::to_string(id));
        return library == app->end() ? Json::object() : library->value(uuid, Json::object());
    }

    /* merge just this library into the latest document while holding the writer lock. */
    template<typename Edit> mc_result update(Edit edit) {
        try {
            const auto file = path();
            const auto lock = files::LockWriter(file);
            if (!lock) {
                return errno == EACCES || errno == EAGAIN ? MC_ERROR_BUSY : MC_ERROR_IO;
            }
            auto document = readDocument(file);
            if (!edit(document)) {
                return MC_OK;
            }
            return files::Replace(file, document.dump(2) + "\n");
        }
        catch (const std::exception&) {
            return MC_ERROR_IO;
        }
    }

    inline mc_result Save(const char* frontend, int32_t id, const std::string& uuid, Json values) {
        return update([&](Json& document) {
            auto& current = document[frontend][std::to_string(id)][uuid];
            if (current == values) {
                return false;
            }
            current = std::move(values);
            return true;
        });
    }

    inline mc_result Remove(int32_t id) {
        return update([&](Json& document) {
            bool changed = false;
            for (auto& app : document) {
                if (app.is_object() && app.erase(std::to_string(id))) {
                    changed = true;
                }
            }
            return changed;
        });
    }
} } }
