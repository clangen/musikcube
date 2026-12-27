#pragma once

#include <string>
#include <unistd.h>

namespace musik { namespace cube {

    inline constexpr char TerminalStartupOption[] = "--launcher-id";

    inline std::string TerminalStartupNotification(const char* launchId) {
        return "user.uid." + std::to_string(getuid()) + ".io.musikcube.terminal." + launchId;
    }
} }
