#include <musikcore/output.h>
#include <musikcore/equalizer.h>
#include <musikcore/playback.h>
#include <musikcore/visualizer.h>
#include <musikcore/plugins.h>
#include <musikcore/paths.h>
#include <musikcore/locale.h>
#include <musikcore/online.h>
#include <musikcore/api-impl/common/error.h>

#include <cmath>

#include <musikcore/api-impl/common/primitives.h>
#include <musikcore/api-impl/sdk/request.h>
#include <musikcore/library/Library.h>
#include <musikcore/library/LocalLibraries.h>
#include <musikcore/api-impl/sdk/settings-shape.h>

/* the ABI fixture only supports read-only views. */
void musik::core::library::LocalLibraries::Shutdown(const LocalLibraryService*) {}

bool musik::core::library::Library::Matches(const LibraryService*) const {
    return false;
}

std::unique_ptr<musik::core::ffi::ContextRuntime> musik::core::ffi::make_context_runtime() {
    return {};
}

mc_result MC_CALL mc_remote_library_settings_read(mc_remote_library_settings_fn read, void*) {
    return read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_remote_library_settings_save(mc_remote_library_settings* profiles) {
    return profiles ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_read(mc_settings_scope scope, const char* key,
    const mc_setting_value* fallback, mc_setting_read_fn read, void*)
{
    using namespace musik::core::ffi;
    return valid_setting_scope(scope) && valid_setting_key(key) && read &&
        fallback && valid_setting_value(*fallback)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_write(mc_settings_scope scope, const mc_setting_entry* entries, size_t count) {
    using namespace musik::core::ffi;
    if (!valid_setting_scope(scope) || !valid_setting_entries(entries, count)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return count ? MC_ERROR_UNSUPPORTED : MC_OK;
}

mc_result MC_CALL mc_settings_save(mc_settings_scope scope) {
    return musik::core::ffi::valid_setting_scope(scope) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_list_keys(mc_settings_scope scope, mc_setting_key_fn read, void*) {
    return read && musik::core::ffi::valid_setting_scope(scope) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}


mc_result MC_CALL mc_settings_open(mc_settings_scope scope, mc_settings_store** store) {
    if (!store || *store) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::valid_setting_scope(scope) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_open_named(const char* name, mc_settings_store** store) {
    if (!store || *store) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::valid_store_name(name) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

void MC_CALL mc_settings_close(mc_settings_store**) {}

mc_result MC_CALL mc_settings_store_read(mc_settings_store* store, const char* key,
    const mc_setting_value* fallback, mc_setting_read_fn read, void* user_data) {
    return store ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_store_write(mc_settings_store* store,
    const mc_setting_entry* entries, size_t count) {
    return store ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_store_save(mc_settings_store* store) {
    return store ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_settings_store_list_keys(mc_settings_store* store, mc_setting_key_fn read, void* user_data) {
    return store ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_plugins_list(const mc_context*, mc_plugin_info_fn read, void*) {
    return read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_plugin_set_enabled(const mc_context*, const char* filename, bool) {
    return musik::core::ffi::valid_text(filename, false) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_plugin_read_settings(const mc_context*, const char* id, mc_plugin_setting_fn read, void*) {
    return read && musik::core::ffi::valid_text(id, false) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_plugin_write_setting(const mc_context*, const char* id, const mc_setting_entry* entry) {
    using namespace musik::core::ffi;
    return entry && valid_text(id, false) && valid_setting_entries(entry, 1)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_plugin_write_settings(const mc_context*, const char* id, const mc_setting_entry* entries, size_t count) {
    using namespace musik::core::ffi;
    return valid_text(id, false) && valid_setting_entries(entries, count) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_output_read_configuration(const mc_context*, mc_output_configuration_fn read, void*) {
    return read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_output_read_driver_configuration(const mc_context*, const char* driver, mc_output_configuration_fn read, void*) {
    return musik::core::ffi::valid_text(driver, false) && read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_output_configure(const mc_context*, const char* driver, const char* deviceId) {
    return musik::core::ffi::valid_text(driver, false) && musik::core::ffi::valid_text(deviceId)
        ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_output_select_driver(const mc_context*, const char* driver) {
    return musik::core::ffi::valid_text(driver, false) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_output_select_device(const mc_context*, const char* driver, const char* deviceId) {
    return musik::core::ffi::valid_text(driver, false) && musik::core::ffi::valid_text(deviceId)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_output_reload(const mc_context*) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_output_set_transport(mc_output_transport transport) {
    return (transport == MC_OUTPUT_GAPLESS || transport == MC_OUTPUT_CROSSFADE)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_playback_get_gain_settings(mc_playback_gain_settings* settings) {
    return settings ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_playback_set_preamp(double decibels) {
    return std::isfinite(decibels) && decibels >= -20.0 && decibels <= 20.0
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_playback_set_replay_gain(mc_replay_gain_mode mode) {
    return (mode == MC_REPLAY_GAIN_DISABLED || mode == MC_REPLAY_GAIN_TRACK || mode == MC_REPLAY_GAIN_ALBUM)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_visualizer_list(const mc_context*, mc_visualizer_list_fn read, void*) {
    return read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_visualizer_show(const mc_context*, size_t) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_visualizer_hide(const mc_context*) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_visualizer_is_visible(const mc_context*, bool* outVisible) {
    return outVisible ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_visualizer_set_spectrum_enabled(const mc_context*, bool) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_visualizer_read_spectrum(const mc_context*, float* bins, size_t capacity, uint32_t* sampleRate) {
    return bins && capacity >= MC_VISUALIZER_SPECTRUM_BINS && sampleRate ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_equalizer_get_state(const mc_context*, mc_equalizer_state* state) {
    return state ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_equalizer_set_enabled(const mc_context*, bool) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_equalizer_set_gains(const mc_context*, const double* gains, size_t count) {
    if (!gains || count != MC_EQUALIZER_BAND_COUNT) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!std::isfinite(gains[i]) || gains[i] < -20.0 || gains[i] > 20.0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_path_read(mc_path_kind kind, mc_path_fn read, void*) {
    return read && kind <= MC_PATH_PLUGINS ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_locale_load(const char* directory) {
    return musik::core::ffi::valid_text(directory, false) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_locale_list(mc_locale_text_fn read, void*) {
    return read ? MC_OK : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_locale_read_selected(mc_locale_text_fn read, void*) {
    return read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_locale_select(const char* locale) {
    return musik::core::ffi::valid_text(locale, false) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_locale_translate(const char* key, mc_locale_text_fn read, void* userData) {
    if (!read || !musik::core::ffi::valid_text(key, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    read(userData, key);
    return MC_OK;
}

mc_result MC_CALL mc_locale_read_integer(const char* key, int32_t* value) {
    return value && musik::core::ffi::valid_text(key, false)
        ? MC_ERROR_NOT_FOUND : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_log_write(mc_log_level level, const char* tag, const char* text) {
    using namespace musik::core::ffi;
    return level <= MC_LOG_ERROR && valid_text(tag) && valid_text(text)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_lyrics_find_async(mc_context* context, const char* artist, const char* title,
    mc_online_text_fn complete, void*, mc_request_id* request)
{
    if (request) {
        *request = 0;
    }
    using namespace musik::core::ffi;
    return context && complete && request && valid_text(artist) && valid_text(title, false)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_lastfm_request_link_async(mc_context* context, mc_lastfm_link_fn complete, void*, mc_request_id* request) {
    if (request) {
        *request = 0;
    }
    return context && complete && request ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_lastfm_complete_link_async(mc_context* context, const char* token,
    mc_online_text_fn complete, void*, mc_request_id* request)
{
    if (request) {
        *request = 0;
    }
    return context && complete && request && musik::core::ffi::valid_text(token, false)
        ? MC_ERROR_UNSUPPORTED
        : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_lastfm_read_account(mc_online_text_fn read, void*) {
    return read ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}

mc_result MC_CALL mc_lastfm_unlink(void) {
    return MC_ERROR_UNSUPPORTED;
}

mc_result MC_CALL mc_plugin_apply_settings(const mc_context*, const char* id) {
    return musik::core::ffi::valid_text(id, false) ? MC_ERROR_UNSUPPORTED : MC_ERROR_INVALID_ARGUMENT;
}
