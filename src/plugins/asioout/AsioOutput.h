/* SPDX-License-Identifier: BSD-3-Clause */

#pragma once

#include <musikcore/plugin.h>

namespace asio {
    mc_result RegisterOutput(const mc_plugin_host& host) noexcept;
}
