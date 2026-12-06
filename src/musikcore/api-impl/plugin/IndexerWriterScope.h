#pragma once

#include "MetadataWriter.h"
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/common/primitives.h>
#include <musikcore/common/Contract.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/IndexerTrackMetadata.h>
#include <musikcore/plugin/indexer.h>
#include <memory>
#include <set>
#include <string>
#include <thread>

namespace musik { namespace core { namespace plugin {

    /* Owns the records created during one scan or track validation callback.
    Each writer entry point checks that the plugin is calling back on the
    thread that entered the callback before accessing its records or the
    indexer's transaction. The writer expires when the callback returns. */
    class IndexerWriterScope {
    public:
        IndexerWriterScope(Indexer& writer, IndexerSource& source)
        : writer(writer), source(source) {}

        ~IndexerWriterScope() {
            for (auto* record : this->records) {
                delete record;
            }
        }

        mc_indexer_writer Table() {
            return {
                .struct_size = sizeof(mc_indexer_writer),
                .context = this,
                .create_record = CreateRecord,
                .get_writer = GetWriter,
                .destroy_record = DestroyRecord,
                .save = Save,
                .remove_uri = RemoveUri,
                .remove_external_id = RemoveExternalId,
                .remove_all = RemoveAll,
                .last_modified = LastModified,
                .checkpoint = Checkpoint,
            };
        }

        bool Failed() const { return this->failed; }

    private:
        bool IsScanThread() const { return std::this_thread::get_id() == scanThread; }

        mc_result Observe(mc_result result) {
            if (result != MC_OK && result != MC_ERROR_NOT_FOUND && result != MC_ERROR_INVALID_ARGUMENT) {
                this->failed = true;
            }
            return result;
        }

        static mc_result MC_CALL CreateRecord(void* context, mc_indexer_track_metadata** output) {
            if (!output || *output) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                auto record = std::make_unique<mc_indexer_track_metadata>();
                self.records.insert(record.get());
                *output = record.release();
                return MC_OK;
            }));
        }

        static mc_result MC_CALL GetWriter(void* context, mc_indexer_track_metadata* record, mc_metadata_writer* output) {
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            if (!output || !self.records.count(record)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            *output = CreateMetadataWriter(*record);
            return MC_OK;
        }

        static void MC_CALL DestroyRecord(void* context, mc_indexer_track_metadata** record) {
            if (!record || !*record) {
                return;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return;
            }
            musik::contract::Assert(self.records.erase(*record) == 1, "destroying a foreign indexer record");
            delete *record;
            *record = nullptr;
        }

        static mc_result MC_CALL Save(void* context, const mc_indexer_track_metadata* record, mc_string_view externalId) {
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            const auto owned = self.records.find(record);
            if (owned == self.records.end() || !ffi::valid_text(externalId, false)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                const std::string id(externalId.data, externalId.length);
                return self.writer.Save(&self.source, **owned, id.c_str()) ? MC_OK : MC_ERROR_IO;
            }));
        }

        static mc_result MC_CALL RemoveUri(void* context, mc_string_view uri) {
            if (!ffi::valid_text(uri, false)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                const std::string text(uri.data, uri.length);
                return self.writer.RemoveByUri(&self.source, text.c_str()) ? MC_OK : MC_ERROR_IO;
            }));
        }

        static mc_result MC_CALL RemoveExternalId(void* context, mc_string_view id) {
            if (!ffi::valid_text(id, false)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                const std::string text(id.data, id.length);
                return self.writer.RemoveByExternalId(&self.source, text.c_str()) ? MC_OK : MC_ERROR_IO;
            }));
        }

        static mc_result MC_CALL RemoveAll(void* context, uint64_t* removed) {
            if (!removed) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                const auto count = self.writer.RemoveAll(&self.source);
                if (count < 0) {
                    return MC_ERROR_IO;
                }
                *removed = static_cast<uint64_t>(count);
                return MC_OK;
            }));
        }

        static mc_result MC_CALL LastModified(void* context, mc_string_view id, int64_t* modified) {
            if (!modified || !ffi::valid_text(id, false)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                const std::string text(id.data, id.length);
                return self.writer.GetLastModifiedTime(&self.source, text.c_str(), *modified)
                    ? MC_OK : MC_ERROR_NOT_FOUND;
            }));
        }

        static mc_result MC_CALL Checkpoint(void* context, uint64_t updated) {
            if (updated > MC_INDEXER_PROGRESS_MAX) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<IndexerWriterScope*>(context);
            if (!self.IsScanThread()) {
                return MC_ERROR_WRONG_THREAD;
            }
            if (self.failed) {
                return MC_ERROR_IO;
            }
            return self.Observe(ffi::exception_barrier(nullptr, [&] {
                return self.writer.CommitProgress(&self.source, static_cast<unsigned>(updated));
            }));
        }

        const std::thread::id scanThread = std::this_thread::get_id();
        Indexer& writer;
        IndexerSource& source;
        std::set<mc_indexer_track_metadata*, std::less<>> records;
        bool failed { false };
    };

} } }
