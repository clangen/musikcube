#pragma once

#include <musikcore/settings.hpp>
#include <vector>

namespace settings {
    namespace api = musik::core::api;

    /* desktop forms add presentation hints to the SDK's field types and constraints. */
    template<typename Label> struct Field : api::SettingField {
        Label label;
        std::string enabledBy;
        bool masked = false;
    };

    template<typename Label> std::vector<Field<Label>> AdvancedFields(Label (*translate)(const wchar_t*, const char*)) {
        using Row = Field<Label>;
        api::Settings store { MC_SETTINGS_APPLICATION };
        auto toggle = [&](const char* key, Label label, bool fallback, const char* enabledBy = "") {
            return Row { { key, store.GetBool(key, fallback) }, label, enabledBy };
        };
        auto integer = [&](const char* key, Label label, int32_t fallback, double minimum, double maximum) {
            return Row { { key, store.GetInt(key, fallback), minimum, maximum }, label };
        };
        auto secret = [&](const char* key, Label label) {
            Row field { { key, store.GetString(key) }, label };
            field.allowEmpty = true;
            field.masked = true;
            return field;
        };

#ifdef __arm__
        constexpr int threads = 2;
#else
        constexpr int threads = 4;
#endif
        return {
            toggle("SaveSessionOnExit", translate(L"save_session", "Save and restore the playback queue"), true),
            toggle("ResumePlaybackOnStartup", translate(L"resume_playback", "Resume playback on startup"), false,
                "SaveSessionOnExit"),
            integer("CrossfadeDurationMs", translate(L"crossfade_ms", "Crossfade duration (ms)"), 1500, 1, 65535),
            integer("PlaybackTrackQueryTimeoutMs", translate(L"track_timeout_ms", "Track lookup timeout (ms)"), 30000,
                1, INT32_MAX),
            integer("IndexerThreadCount", translate(L"indexer_threads", "Scanner threads"), threads, 1, 32),
            integer("IndexerTransactionInterval", translate(L"indexer_interval", "Files per database update"), 300, 1,
                1024),
            toggle("RemoveMissingFiles", translate(L"remove_missing", "Remove missing files from the library"), true),
            toggle("IndexerLogEnabled", translate(L"indexer_log", "Write a scan log"), false),
            secret("AuddioApiToken", translate(L"audd_token", "AudD API token for lyrics")),
        };
    }

    template<typename Label>
    void SaveAdvanced(const std::vector<Field<Label>>& fields, const std::vector<api::SettingValue>& draft) {
        std::vector<mc_setting_entry> changes, previous;
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto& field = fields[i];
            if (draft.at(i) == field.value) {
                continue;
            }

            /* entries borrow UTF-8 data from the form until `Write()` returns. */
            auto entry = [&](const auto& value) {
                return api::Setting(field.key.c_str(), value);
            };
            changes.push_back(std::visit(entry, draft[i]));
            previous.push_back(std::visit(entry, field.value));
        }

        if (!changes.empty()) {
            api::Settings store { MC_SETTINGS_APPLICATION };
            store.Write(changes);
            if (auto status = store.Save(); status != MC_OK) {
                store.Write(previous);
                throw api::Error(status);
            }
        }
    }
}
