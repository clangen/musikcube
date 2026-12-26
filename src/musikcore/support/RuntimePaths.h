#pragma once

#include <musikcore/common/Filesystem.h>
#include <musikcore/common/String.h>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

namespace musik { namespace core { namespace paths {
#if defined(__APPLE__) && TARGET_OS_IOS
    inline constexpr char PluginDirectory[] = "/Frameworks/";
    inline constexpr char DataDirectory[] = "/Library/Application Support";
#else
    inline constexpr char PluginDirectory[] = "/plugins/";
    inline constexpr char DataDirectory[] = "/.config/";
#endif

    /* return the file to load, or an empty path for unrelated directory entries. */
    inline std::filesystem::path PluginExecutablePath(const std::filesystem::path& entry) {
#if defined(__APPLE__) && TARGET_OS_IOS
        /* the executable inside a framework has the same name as the bundle stem. */
        if (entry.extension() == ".framework" && entry.filename().native().starts_with("musikcore_plugin_")) {
            return entry / entry.stem();
        }
#elif defined(_WIN32)
        if (sdk::str::ToLowerCopy(sdk::fs::pathToUtf8(entry.extension())) == ".dll") {
            return entry;
        }
#elif defined(__APPLE__)
        if (entry.extension() == ".dylib") {
            return entry;
        }
#else
        if (entry.extension() == ".so") {
            return entry;
        }
#endif
        return {};
    }
} } }
