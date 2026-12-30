#pragma once

#include <musikcore/context.hpp>
#include <musikcore/settings.hpp>
#include <memory>

namespace musik { namespace cube {
    class LibraryConnections;

    enum class LibraryMode {
        Local,
        Remote,
        LocalViaDaemon,
    };

    bool DaemonAvailable();
    LibraryMode GetLibraryMode(const LibraryConnections& connections, const core::api::Settings& settings);

    std::unique_ptr<core::api::Context> CreateLibraryContext(
        const mc_context_options& options, core::api::Settings& settings);
    mc_result CloseLibraryContext(core::api::Context& context, core::api::Settings& settings);

    mc_result RestoreDaemonMode(core::api::Context& context, core::api::Settings& settings);
    mc_result EnterDaemonMode(core::api::Context& context, core::api::Settings& settings);
    mc_result LeaveDaemonMode(core::api::Context& context, core::api::Settings& settings);
    void ShowLibraryModeError();
    void ShowLocalDaemonInformation();
} }
