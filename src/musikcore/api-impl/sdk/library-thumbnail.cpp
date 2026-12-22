#include "library-operations.h"
#include "context-internal.h"
#include "../common/error.h"
#include <musikcore/common/Filesystem.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <fstream>

namespace musik { namespace core { namespace library {

    mc_result ReadThumbnail(
        const Library& library, int64_t id, std::vector<uint8_t>& bytes, std::stop_token canceled)
    {
        if (!library.Service()) {
            return MC_ERROR_UNSUPPORTED;
        }
        constexpr size_t MaxThumbnailBytes = 8 * 1024 * 1024;
        if (library.Kind() == musik::core::LibraryService::Type::Remote) {
            const auto remote = std::static_pointer_cast<RemoteLibraryService>(library.Service());
            if (!library.Matches(remote.get()) || !remote->ReadThumbnail(id, bytes, MaxThumbnailBytes, canceled) ||
                !library.Matches(remote.get()))
            {
                return MC_ERROR_IO;
            }
            return bytes.empty() ? MC_ERROR_NOT_FOUND : MC_OK;
        }
        const auto file = sdk::fs::pathFromUtf8(library.Locator()) / "thumbs" / (std::to_string(id) + ".jpg");
        std::ifstream stream(file, std::ios::binary | std::ios::ate);
        if (!stream) {
            return MC_ERROR_NOT_FOUND;
        }
        const auto size = stream.tellg();
        if (size <= 0 || size > static_cast<std::streamoff>(MaxThumbnailBytes)) {
            return MC_ERROR_IO;
        }
        if (canceled.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        bytes.resize(static_cast<size_t>(size));
        stream.seekg(0);
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
        return stream ? MC_OK : MC_ERROR_IO;
    }

    mc_result ReadThumbnailAsync(const musik::core::ffi::LibraryRequestContext& requestContext, int64_t id,
        mc_thumbnail_completion_fn callback, void* data, mc_request_id* request)
    {
        if (!requestContext.library->Service()) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto bytes = std::make_shared<std::vector<uint8_t>>();
        auto read = [library = requestContext.library, id, bytes](std::stop_token stop) {
            return ReadThumbnail(*library, id, *bytes, stop);
        };

        auto completion = [callback, data, bytes](mc_result status) {
            const ffi::CompletionError error(status, "Load album artwork");
            callback(status, status == MC_OK ? mc_byte_view { bytes->data(), bytes->size() } : mc_byte_view {},
                error.Get(), data);
        };

        return requestContext.Read(requestContext.context->blockingIoDispatcher, read, completion, request);
    }
} } }
