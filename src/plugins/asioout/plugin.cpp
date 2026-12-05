/* SPDX-License-Identifier: BSD-3-Clause */

#include "AsioOutput.h"
#include <plugins/common/PluginVersion.h>

namespace {
    mc_result MC_CALL initialize(const mc_plugin_host* host, void** state, mc_error**) {
        *state = nullptr;
        return asio::RegisterOutput(*host);
    }

    void MC_CALL shutdown(void*) {}
}

extern "C" MC_PLUGIN_API mc_result MC_CALL mc_plugin_get_api(
    uint32_t version, const mc_plugin_host* host, mc_plugin_api* plugin, mc_error** error)
{
    const auto result = mc_plugin_host_validate(version, host, plugin, error);
    if (result != MC_OK) {
        return result;
    }
    *plugin = MC_PLUGIN_API_DEFAULT;
    plugin->id = { "4c9ea57b-2892-4de3-b0db-05b9e4ae3f33", 36 };
    plugin->name = { "ASIO", 4 };
    plugin->version = musik::cube::PluginVersion;
    plugin->author = { "musikcube team", 14 };
    plugin->initialize = initialize;
    plugin->shutdown = shutdown;
    return MC_OK;
}
