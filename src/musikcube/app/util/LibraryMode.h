#pragma once

#include <musikcore/context.hpp>
#include <musikcore/settings.hpp>
#include <memory>
#include <span>

namespace musik { namespace cube {
    enum class LibraryMode {
        Local,
        Remote,
        LocalViaDaemon,
    };

    std::span<const LibraryMode> AvailableLibraryModes();
    LibraryMode GetLibraryMode(core::api::Context& context, const core::api::Settings& settings);
    const char* LibraryModeLabel(LibraryMode mode);

    std::unique_ptr<core::api::Context> CreateLibraryContext(
        const mc_context_options& options, core::api::Settings& settings);
    mc_result CloseLibraryContext(core::api::Context& context, core::api::Settings& settings);

    mc_result ApplySavedLibraryMode(core::api::Context& context, core::api::Settings& settings);
    mc_result SelectLibraryMode(core::api::Context& context, core::api::Settings& settings, LibraryMode mode);
    void ShowLibraryModeError();
    void ShowLocalDaemonInformation();
} }
