#ifndef MUSIKCORE_SETTINGS_HPP
#define MUSIKCORE_SETTINGS_HPP

#include <musikcore/context.hpp>
#include <musikcore/settings.h>

#include <initializer_list>
#include <variant>
#include <memory>
#include <vector>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_settings
     * @{
     */

    /** A Boolean, integer, number, or string setting. */
    using SettingValue = std::variant<bool, int32_t, double, std::string>;

    /** Owns an editable setting and its constraints. Copyable and movable. */
    struct SettingField {
        /** Key used to read or write this setting. */
        std::string key;
        /** Current value. */
        SettingValue value;
        /** Minimum numeric value. */
        double minimum = 0;
        /** Maximum numeric value. */
        double maximum = 0;
        /** Number of decimal places to display. */
        int32_t precision = 0;
        /** Allowed text values. An empty list permits unrestricted text. */
        std::vector<std::string> choices;
        /** Whether an unrestricted text value can be empty. */
        bool allowEmpty = false;
    };

    /**
     * Make an entry for Settings::Write(). Keep the key and any text value alive until Write()
     * returns.
     * @thread_any
     */
    inline mc_setting_entry Setting(const char* key, bool value) {
        mc_setting_entry entry { key, { MC_SETTING_BOOLEAN, {} } };
        entry.value.data.boolean = value;
        return entry;
    }

    /**
     * Make an entry for Settings::Write(). Keep the key and any text value alive until Write()
     * returns.
     * @thread_any
     */
    inline mc_setting_entry Setting(const char* key, int32_t value) {
        mc_setting_entry entry { key, { MC_SETTING_INTEGER, {} } };
        entry.value.data.integer = value;
        return entry;
    }

    /**
     * Make an entry for Settings::Write(). Keep the key and any text value alive until Write()
     * returns.
     * @thread_any
     */
    inline mc_setting_entry Setting(const char* key, double value) {
        mc_setting_entry entry { key, { MC_SETTING_NUMBER, {} } };
        entry.value.data.number = value;
        return entry;
    }

    /**
     * Make an entry for Settings::Write(). Keep the key and any text value alive until Write()
     * returns.
     * @thread_any
     */
    inline mc_setting_entry Setting(const char* key, std::string_view value) {
        mc_setting_entry entry { key, { MC_SETTING_TEXT, {} } };
        entry.value.data.text = { value.data(), value.size() };
        return entry;
    }

    /**
     * Make an entry for Settings::Write(). Keep the key and any text value alive until Write()
     * returns.
     * @thread_any
     */
    inline mc_setting_entry Setting(const char* key, const char* value) {
        return Setting(key, value ? std::string_view(value) : std::string_view {});
    }

    /** Identifies a shared setting store. Reads never store the fallback. Copyable and movable. */
    class Settings {
    public:
        /**
         * Select the store to use for subsequent reads, writes, and saves.
         * @thread_any
         */
        explicit Settings(mc_settings_scope scope) {
            mc_settings_store* store = nullptr;
            const auto status = mc_settings_open(scope, &store);
            if (status != MC_OK) {
                throw Error(status);
            }
            this->store.reset(store, [](mc_settings_store* value) { mc_settings_close(&value); });
        }

        /**
         * Open an app-owned store by name. Save changes before releasing the last copy.
         * @thread_any
         */
        explicit Settings(const char* name) {
            mc_settings_store* store = nullptr;
            const auto status = mc_settings_open_named(name, &store);
            if (status != MC_OK) {
                throw Error(status);
            }
            this->store.reset(store, [](mc_settings_store* value) { mc_settings_close(&value); });
        }

        /**
         * Read a Boolean setting. Missing or incompatible values use the fallback.
         * @thread_any
         */
        bool GetBool(const std::string& key, bool fallback = false) const {
            mc_setting_value value { MC_SETTING_BOOLEAN, {} };
            value.data.boolean = fallback;
            bool result = fallback;
            this->Read(key, value, [](void* data, const mc_setting_value* stored) {
                *static_cast<bool*>(data) = stored->data.boolean;
            }, &result);
            return result;
        }

        /**
         * Read an integer setting. Missing, fractional or out-of-range values use the fallback.
         * @thread_any
         */
        int32_t GetInt(const std::string& key, int32_t fallback = 0) const {
            mc_setting_value value { MC_SETTING_INTEGER, {} };
            value.data.integer = fallback;
            int32_t result = fallback;
            this->Read(key, value, [](void* data, const mc_setting_value* stored) {
                *static_cast<int32_t*>(data) = stored->data.integer;
            }, &result);
            return result;
        }

        /**
         * Read a numeric setting. Missing or incompatible values use the fallback.
         * @thread_any
         */
        double GetDouble(const std::string& key, double fallback = 0.0) const {
            mc_setting_value value { MC_SETTING_NUMBER, {} };
            value.data.number = fallback;
            double result = fallback;
            this->Read(key, value, [](void* data, const mc_setting_value* stored) {
                *static_cast<double*>(data) = stored->data.number;
            }, &result);
            return result;
        }

        /**
         * Read a text setting. Missing or incompatible values use the fallback. An empty stored
         * string also uses a nonempty fallback.
         * @thread_any
         */
        std::string GetString(const std::string& key, std::string_view fallback = {}) const {
            mc_setting_value value { MC_SETTING_TEXT, {} };
            value.data.text = { fallback.data(), fallback.size() };
            std::string result;
            this->Read(key, value, [](void* data, const mc_setting_value* stored) {
                *static_cast<std::string*>(data) = AsStringView(stored->data.text);
            }, &result);
            return result;
        }

        /**
         * Update a Boolean setting in memory. Call Save() to persist it.
         * @thread_any
         */
        void SetBool(const std::string& key, bool value) {
            this->Write({ Setting(checkedKey(key), value) });
        }

        /**
         * Update a integer setting in memory. Call Save() to persist it.
         * @thread_any
         */
        void SetInt(const std::string& key, int32_t value) {
            this->Write({ Setting(checkedKey(key), value) });
        }

        /**
         * Update a numeric setting in memory. Call Save() to persist it.
         * @thread_any
         */
        void SetDouble(const std::string& key, double value) {
            this->Write({ Setting(checkedKey(key), value) });
        }

        /**
         * Update a text setting in memory. Call Save() to persist it.
         * @thread_any
         */
        void SetString(const std::string& key, std::string_view value) {
            this->Write({ Setting(checkedKey(key), value) });
        }

        /**
         * Update the settings together in memory. Later entries with the same key take precedence.
         * Throws Error if the batch is rejected.
         * @thread_any
         */
        void Write(std::initializer_list<mc_setting_entry> entries) {
            this->Write(entries.begin(), entries.size());
        }

        /**
         * Update the settings together in memory. Later entries with the same key take precedence.
         * Throws Error if the batch is rejected.
         * @thread_any
         */
        void Write(const std::vector<mc_setting_entry>& entries) {
            this->Write(entries.data(), entries.size());
        }

        /**
         * Return a copy of the keys in this store.
         * @thread_any
         */
        std::vector<std::string> Keys() const {
            std::vector<std::string> keys;
            const auto status = mc_settings_store_list_keys(this->store.get(), [](void* data, const char* key) {
                static_cast<std::vector<std::string>*>(data)->emplace_back(key);
            }, &keys);
            if (status != MC_OK) {
                throw Error(status);
            }
            return keys;
        }

        /**
         * Write the current store to disk. Returns MC_ERROR_IO if saving fails.
         * @thread_any
         */
        mc_result Save() {
            return mc_settings_store_save(this->store.get());
        }

    private:
        static const char* checkedKey(const std::string& key) {
            if (detail::hasEmbeddedNull(key)) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
            return key.c_str();
        }

        void Write(const mc_setting_entry* entries, size_t count) {
            const auto status = mc_settings_store_write(this->store.get(), entries, count);
            if (status != MC_OK) {
                throw Error(status);
            }
        }

        void Read(const std::string& key, const mc_setting_value& fallback, mc_setting_read_fn read, void* data) const {
            const auto status = mc_settings_store_read(this->store.get(), checkedKey(key), &fallback, read, data);
            if (status != MC_OK) {
                throw Error(status);
            }
        }

        std::shared_ptr<mc_settings_store> store;
    };

    /** @} */
} } }

#endif
