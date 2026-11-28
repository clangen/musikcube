#include "library-operations.h"
#include "request.h"
#include "../common/error.h"
#include <common/FilesystemPath.h>
#include <musikcore/library/RemoteLibraryBackend.h>
#include <fstream>

namespace musik { namespace core { namespace library {

    mc_result ReadThumbnail(
        const LibraryView& view, int64_t id, std::vector<uint8_t>& bytes, std::stop_token canceled)
    {
        if (!view.NativeBackend()) {
            return MC_ERROR_UNSUPPORTED;
        }
        constexpr size_t MaxThumbnailBytes = 8 * 1024 * 1024;
        if (view.Kind() == musik::core::LibraryBackend::Type::Remote) {
            const auto remote = std::static_pointer_cast<RemoteLibraryBackend>(view.NativeBackend());
            if (!view.Matches(remote.get()) || !remote->ReadThumbnail(id, bytes, MaxThumbnailBytes, canceled) ||
                !view.Matches(remote.get()))
            {
                return MC_ERROR_IO;
            }
            return bytes.empty() ? MC_ERROR_NOT_FOUND : MC_OK;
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
        return stream ? MC_OK : MC_ERROR_IO;
    }

    mc_result ReadThumbnailAsync(const LibraryView& view, mc_context* context, int64_t id,
        mc_thumbnail_completion_fn completion, void* data, mc_request_id* request)
    {
        if (!view.NativeBackend()) {
            return MC_ERROR_UNSUPPORTED;
        }
        const auto bytes = std::make_shared<std::vector<uint8_t>>();
        const auto stop = std::make_shared<std::stop_source>();
        return ffi::submit_request(context,
            [origin = view.shared_from_this(), id, bytes, stop] {
                return ReadThumbnail(*origin, id, *bytes, stop->get_token());
            },
            [completion, bytes](mc_result status, void* userData) {
                const ffi::CompletionError error(status, "Load album artwork");
                completion(status, status == MC_OK ? mc_byte_view { bytes->data(), bytes->size() } : mc_byte_view {},
                    error.Get(), userData);
            },
            data, request, {}, ffi::RequestEffect::Read, nullptr, [stop] { stop->request_stop(); });
    }
} } }
