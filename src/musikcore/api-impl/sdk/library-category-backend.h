#pragma once

#include "library-operation-submit.h"

namespace musik { namespace core { namespace library {
    mc_result HandleLibraryBrowse(Library::Shared view, mc_context* context,
        const mc_library_request& request, LibraryBackendCompletion completion,
        mc_request_id* id, const void* owner);

    mc_result CopyBackendCategories(const mc_library_result& result, LibraryBackendResult& output);
} } }
