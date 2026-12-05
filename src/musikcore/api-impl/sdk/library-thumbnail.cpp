#include "library-operation-submit.h"
#include "library-operations.h"
#include "request.h"
#include "../common/error.h"
#include <musikcore/common/Filesystem.h>
#include <musikcore/plugin/library-operation.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <fstream>

namespace musik { namespace core { namespace library {

    mc_result ReadThumbnail(
        const Library& view, int64_t id, std::vector<uint8_t>& bytes, std::stop_token canceled)
    {
        if (!view.Service()) {
            return MC_ERROR_UNSUPPORTED;
        }
        constexpr size_t MaxThumbnailBytes = MC_LIBRARY_MAX_THUMBNAIL_BYTES;
        if (!view.Reader()) {
            const auto remote = std::static_pointer_cast<RemoteLibraryService>(view.Service());
            if (!view.Matches(remote.get()) || !remote->ReadThumbnail(id, bytes, MaxThumbnailBytes, canceled) ||
                !view.Matches(remote.get()))
            {
                return MC_ERROR_IO;
            }
            return bytes.empty() ? MC_ERROR_NOT_FOUND : MC_OK;
        }
        if (view.Service()->GetConnectionState() != LibraryService::ConnectionState::Connected) {
            return MC_ERROR_IO;
        }
        const auto file = sdk::fs::pathFromUtf8(view.Locator()) / "thumbs" / (std::to_string(id) + ".jpg");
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
        return stream && view.Service()->GetConnectionState() == LibraryService::ConnectionState::Connected
            ? MC_OK : MC_ERROR_IO;
    }

    mc_result QueueThumbnailRead(Library::Shared view, mc_context* context, int64_t id,
        LibraryBackendCompletion completion, mc_request_id* request, const void* owner)
    {
        if (!view->Service()) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (!context) {
            std::vector<uint8_t> bytes;
            const auto status = ReadThumbnail(*view, id, bytes, {});
            completion(status, std::move(bytes), nullptr);
            return MC_OK;
        }
        const auto bytes = std::make_shared<std::vector<uint8_t>>();
        const auto stop = std::make_shared<std::stop_source>();
        return ffi::submit_request(context,
            [view = std::move(view), id, bytes, stop]() -> mc_result {
                return ReadThumbnail(*view, id, *bytes, stop->get_token());
            },
            [completion = std::move(completion), bytes](mc_result status, void*) {
                const ffi::CompletionError error(status, "Load album artwork");
                LibraryBackendResult result;
                if (status == MC_OK) {
                    result = std::move(*bytes);
                }
                completion(status, std::move(result), error.Get());
            },
            nullptr, request, {}, ffi::RequestEffect::Read, owner, [stop] { stop->request_stop(); });
    }
} } }
