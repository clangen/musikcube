#pragma once

#include "../../musikcore/common/version.h"
#include <musikcore/plugin.h>

namespace musik { namespace cube {
    inline constexpr mc_string_view PluginVersion { MUSIKCUBE_VERSION, sizeof(MUSIKCUBE_VERSION) - 1 };
} }
