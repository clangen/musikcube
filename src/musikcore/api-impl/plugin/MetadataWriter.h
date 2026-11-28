#pragma once

#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/common/primitives.h>
#include <musikcore/plugin/metadata.h>
#include <climits>
#include <string>

namespace musik { namespace core { namespace plugin {

    /* Bind the call-scoped plugin writer to the indexer's pending metadata. */
    template<class Store>
    mc_metadata_writer CreateMetadataWriter(Store& store) {
        return {
            .struct_size = sizeof(mc_metadata_writer),
            .context = &store,
            .set_value = [](void* context, mc_string_view key, mc_string_view value) -> mc_result {
                if (!ffi::valid_text(key, false) || !ffi::valid_text(value, false)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return ffi::exception_barrier(nullptr, [&] {
                    const std::string keyText(key.data, key.length);
                    const std::string valueText(value.data, value.length);
                    static_cast<Store*>(context)->SetValue(keyText.c_str(), valueText.c_str());
                    return MC_OK;
                });
            },
            .clear = [](void* context, mc_string_view key) -> mc_result {
                if (!ffi::valid_text(key, false)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return ffi::exception_barrier(nullptr, [&] {
                    const std::string text(key.data, key.length);
                    static_cast<Store*>(context)->ClearValue(text.c_str());
                    return MC_OK;
                });
            },
            .contains = [](void* context, mc_string_view key, uint32_t* present) -> mc_result {
                if (!ffi::valid_text(key, false) || !present) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return ffi::exception_barrier(nullptr, [&] {
                    const std::string text(key.data, key.length);
                    *present = static_cast<Store*>(context)->Contains(text.c_str()) ? 1 : 0;
                    return MC_OK;
                });
            },
            .set_artwork = [](void* context, mc_byte_view bytes) -> mc_result {
                if (!bytes.data || !bytes.length || bytes.length > static_cast<size_t>(INT_MAX)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return ffi::exception_barrier(nullptr, [&] {
                    static_cast<Store*>(context)->SetThumbnail(reinterpret_cast<const char*>(bytes.data),
                        static_cast<long>(bytes.length));
                    return MC_OK;
                });
            },
            .contains_artwork = [](void* context, uint32_t* present) -> mc_result {
                if (!present) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return ffi::exception_barrier(nullptr, [&] {
                    *present = static_cast<Store*>(context)->ContainsThumbnail() ? 1 : 0;
                    return MC_OK;
                });
            },
            .set_replay_gain = [](void* context, const mc_replay_gain_values* gain) -> mc_result {
                if (!gain || gain->struct_size < sizeof(*gain)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                return ffi::exception_barrier(nullptr, [&] {
                    static_cast<Store*>(context)->SetReplayGain(*gain);
                    return MC_OK;
                });
            },
        };
    }

} } }
