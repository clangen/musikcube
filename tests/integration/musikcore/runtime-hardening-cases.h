#pragma once

#include <musikcore/indexer.h>

namespace runtime_tests {
    enum class MigrationFailure { None, Completion, Metadata };

    bool checkDspProcessing();
    bool checkDspFailure();
    bool checkServerTranscode();
    bool checkServices();
    bool checkPluginDirectory();
    bool prepareMigration();
    bool resumeMigration(MigrationFailure failure);
    bool verifyMigrationComplete();
    bool checkVisualizerSession();
    bool checkStreamSdkContract();
#ifdef _WIN32
    bool checkWindowsPlugins();
#endif
    bool checkRegistry();
    bool checkStartup();
    bool checkWriteTransactions();
    bool checkReadIsolation();
    bool checkIndependentLibraryWorkers();
    bool checkLockedReadShutdown();
    bool checkDatabaseFailure();
    bool checkOwner();
    bool checkFileScan(int readers);
    bool checkIndexerDelivery();
    bool checkIndexerAllocation(mc_indexer_event_type failure);
    bool checkIndexerCancel();
    bool checkIndexerProviderCancel();
    bool checkCaches();
}
