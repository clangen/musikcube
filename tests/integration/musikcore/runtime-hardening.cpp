#include "runtime-hardening-cases.h"
#include "../../support/check.h"

#include <string_view>

using namespace runtime_tests;

/* each case runs in its own process and isolated configuration root. */
int main(int argc, char** argv) {
    if (!TEST_CHECK(argc == 2)) {
        return 1;
    }
    const std::string_view mode(argv[1]);
#ifdef TEST_SERVER_TRANSCODE
    if (mode == "server_transcode") {
        return checkServerTranscode() ? 0 : 1;
    }
#endif
#ifdef TEST_DSP_PROCESSING
    if (mode == "dsp_failure") {
        return checkDspFailure() ? 0 : 1;
    }
    if (mode == "dsp_processing") {
        return checkDspProcessing() ? 0 : 1;
    }
#endif
    if (mode == "parallel_file_scan" || mode == "serial_file_scan") {
        return checkFileScan(mode == "parallel_file_scan" ? 3 : 1) ? 0 : 1;
    }
    if (mode == "indexer_delivery") {
        return checkIndexerDelivery() ? 0 : 1;
    }
    if (mode == "indexer_progress_failure") {
        return checkIndexerAllocation(MC_INDEXER_PROGRESS) ? 0 : 1;
    }
    if (mode == "indexer_start_failure") {
        return checkIndexerAllocation(MC_INDEXER_STARTED) ? 0 : 1;
    }
    if (mode == "indexer_finish_failure") {
        return checkIndexerAllocation(MC_INDEXER_FINISHED) ? 0 : 1;
    }
    if (mode == "indexer_cancel") {
        return checkIndexerCancel() ? 0 : 1;
    }
    if (mode == "indexer_provider_cancel") {
        return checkIndexerProviderCancel() ? 0 : 1;
    }
#ifdef _WIN32
    if (mode == "windows_plugins") {
        return checkWindowsPlugins() ? 0 : 1;
    }
#endif
    if (mode == "stream_sdk_contract") {
        return checkStreamSdkContract() ? 0 : 1;
    }
    if (mode == "migration_prepare") {
        return prepareMigration() ? 0 : 1;
    }
    if (mode == "migration_fail_completion") {
        return resumeMigration(MigrationFailure::Completion) ? 0 : 1;
    }
    if (mode == "migration_fail_metadata") {
        return resumeMigration(MigrationFailure::Metadata) ? 0 : 1;
    }
    if (mode == "migration_resume") {
        return resumeMigration(MigrationFailure::None) ? 0 : 1;
    }
    if (mode == "migration_verify") {
        return verifyMigrationComplete() ? 0 : 1;
    }
    if (mode == "visualizer_session") {
        return checkVisualizerSession() ? 0 : 1;
    }
    if (mode == "plugin_directory") {
        return checkPluginDirectory() ? 0 : 1;
    }
    if (mode == "services") {
        return checkServices() ? 0 : 1;
    }
    if (mode == "registry") {
        return checkRegistry() ? 0 : 1;
    }
    if (mode == "startup") {
        return checkStartup() ? 0 : 1;
    }
    if (mode == "write_transactions") {
        return checkWriteTransactions() ? 0 : 1;
    }
    if (mode == "read_isolation") {
        return checkReadIsolation() ? 0 : 1;
    }
    if (mode == "independent_library_workers") {
        return checkIndependentLibraryWorkers() ? 0 : 1;
    }
    if (mode == "locked_read_shutdown") {
        return checkLockedReadShutdown() ? 0 : 1;
    }
    if (mode == "database_failure") {
        return checkDatabaseFailure() ? 0 : 1;
    }
    if (mode == "owner") {
        return checkOwner() ? 0 : 1;
    }
    if (mode == "caches") {
        return checkCaches() ? 0 : 1;
    }
    return 1;
}
