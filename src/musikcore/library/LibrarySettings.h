#pragma once

#include <string>

namespace musik { namespace core { namespace library {
    /* read once on the scan worker before starting its write transaction. */
    bool ShouldRemoveMissingFiles(const std::string& database);
} } }
