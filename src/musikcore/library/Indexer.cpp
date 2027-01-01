//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"
#include "musikcore/common/Filesystem.h"

#include <musikcore/debug.h>
#include <musikcore/library/Indexer.h>

#include <musikcore/config.h>
#include <musikcore/debug.h>
#include <musikcore/library/IndexerTrackMetadata.h>
#include <musikcore/library/query/util/PlaylistOrder.h>
#include <musikcore/library/query/util/TrackQueryFragments.h>
#include <musikcore/library/query/MigrationScanQuery.h>
#include <musikcore/library/query/IndexerPathsQuery.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/db/Connection.h>
#include <musikcore/db/Statement.h>
#include <musikcore/support/Common.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/api-impl/plugin/Analyzer.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/common/Contract.h>
#include <musikcore/api-impl/plugin/IndexerSource.h>
#include <musikcore/api-impl/plugin/TagReader.h>
#include <limits>
#include <new>
#include <stdexcept>
#include <system_error>
#include <musikcore/audio/Stream.h>
#include <asio/thread_pool.hpp>
#include <asio/packaged_task.hpp>

#include <filesystem>
#include <algorithm>
#include <atomic>
#include <functional>


constexpr const char* TAG = "Indexer";
constexpr size_t TRANSACTION_INTERVAL = 300;
constexpr auto MAX_BATCH_DURATION = std::chrono::milliseconds(250);

#ifdef __arm__
constexpr int DEFAULT_MAX_THREADS = 2;
#else
constexpr int DEFAULT_MAX_THREADS = 4;
#endif

using musik::core::sdk::fs::pathToUtf8;

namespace std {
    namespace fs = std::filesystem;
}

using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::core::audio;
using namespace musik::core::library;
using namespace musik::core::db;
using namespace musik::core::library::query;

Indexer::Indexer(library::LocalLibraryService& library, std::atomic<bool>& hasPaths)
: libraryPath(library.GetLibraryDirectory())
, library(library)
, hasPaths(hasPaths)
, state(StateStopped)
, incrementalUrisScanned(0)
, totalUrisScanned(0)
, prefs(Settings::ForComponent(prefs::components::Settings)) {
    if (this->prefs->GetBool(prefs::keys::IndexerLogEnabled, false)) {
        this->logFile.open(sdk::fs::pathFromUtf8(this->libraryPath) / "indexer_log.txt");
    }

    for (const auto& info : musik::core::plugin::ListPlugins()) {
        if (!info.enabled) {
            continue;
        }

        if (const auto factory = musik::core::plugin::FindTagReaderFactory(info.id)) {
            this->tagReaders.push_back(std::make_shared<musik::core::plugin::TagReader>(factory, info.name));
        }

        if (const auto factory = musik::core::plugin::FindIndexerSourceFactory(info.id)) {
            try {
                this->sources.push_back(
                    std::make_shared<musik::core::plugin::IndexerSource>(factory, info.id, info.name, *this));
            }
            catch (const std::runtime_error& error) {
                const auto message = "could not start indexer source " + info.name + ": " + error.what();
                debug::error(TAG, message);
                musik::contract::Assert(false, message.c_str());
            }
        }
    }

    std::set<int> sourceIds;
    for (const auto& source : this->sources) {
        if (!sourceIds.insert(source->SourceId()).second) {
            throw std::runtime_error("indexer source IDs must be unique");
        }
        this->sourceDescriptions.emplace_back(source->SourceId(), source->Label());
    }
    /* the library worker has not started yet. read paths on the writer
    before it switches from immediate lock failures to waiting. */
    auto& connection = library.GetConnection();
    IndexerPathsQuery readPaths;
    if (!readPaths.Run(connection)) {
        throw std::system_error(
            std::make_error_code(connection.IsBusy() ? std::errc::device_or_resource_busy : std::errc::io_error),
            "Could not read indexer paths");
    }
    for (const auto& [id, path] : readPaths.GetResult()) {
        this->paths.push_back(path);
    }
    this->hasPaths = !this->paths.empty();
}

Indexer::~Indexer() {
    this->Shutdown();
}

void Indexer::Shutdown() {
    std::deque<SyncContext> pending;
    {
        std::lock_guard lock(this->stateMutex);
        if (this->shuttingDown) {
            return;
        }
        this->shuttingDown = true;
        this->pendingSourceRescans.clear();
        pending.swap(this->syncQueue);
        this->state = StateStopping;
    }
    for (const auto& scan : pending) {
        scan.Complete(MC_ERROR_CANCELLED);
    }
    {
        std::lock_guard lifecycle(this->sourceLifecycleMutex);
        std::shared_ptr<plugin::IndexerSource> source;
        std::shared_ptr<audio::Stream> analysis;
        {
            std::lock_guard lock(this->stateMutex);
            source = this->currentSource;
            analysis = this->analysisStream;
        }
        if (source) {
            source->Interrupt();
        }
        if (analysis) {
            analysis->Interrupt();
        }
    }
    musik::contract::Assert(this->indexerDispatcher.Shutdown() == MC_OK, "could not stop the indexer worker");
    this->state = StateStopped;

    /* the registry unloads before the library is destroyed. release plugin
    instances now, after workers stop and while their code is still mapped. */
    this->sources.clear();
    this->tagReaders.clear();
}

mc_result Indexer::Schedule(mc_indexer_scan type, runtime::Dispatcher::Completion completion) {
    std::lock_guard lock(this->stateMutex);
    return this->QueueScanLocked(type, AllSources, std::move(completion));
}

void Indexer::Cancel() {
    StateVersion scanVersion;
    std::deque<SyncContext> pending;
    bool interrupt;
    {
        std::lock_guard lock(this->stateMutex);
        pending.swap(this->syncQueue);
        scanVersion = this->scanVersion;
        interrupt = this->state == StateIndexing && !this->cancelRequested.exchange(true);
    }
    for (const auto& scan : pending) {
        scan.Complete(MC_ERROR_CANCELLED);
    }
    if (!interrupt) {
        return;
    }

    std::lock_guard lifecycle(this->sourceLifecycleMutex);
    std::shared_ptr<musik::core::plugin::IndexerSource> source;
    audio::Stream::Shared analysis;
    {
        std::lock_guard lock(this->stateMutex);
        if (this->state == StateIndexing && scanVersion == this->scanVersion && this->Bail()) {
            source = this->currentSource;
            analysis = this->analysisStream;
        }
    }
    this->InterruptSource(source, scanVersion);
    if (analysis) {
        analysis->Interrupt();
    }
}

void Indexer::InterruptSource(const std::shared_ptr<musik::core::plugin::IndexerSource>& source, StateVersion scanVersion) {
    if (!source) {
        return;
    }
    /* serialize interruption with provider reset, but allow callbacks to reenter
    Cancel. a delayed interrupt must never spill into a later scan scanVersion. */
    std::lock_guard lifecycle(this->sourceLifecycleMutex);
    bool interrupt;
    {
        std::lock_guard state(this->stateMutex);
        interrupt = scanVersion == this->scanVersion && this->currentSource == source && this->Bail();
    }
    if (interrupt) {
        source->Interrupt();
    }
}

mc_result Indexer::QueueScanLocked(mc_indexer_scan type, int sourceId, runtime::Dispatcher::Completion completion) {
    if (this->shuttingDown) {
        return MC_ERROR_BUSY;
    }

    /* only pending scans can share work. a running scan may have already
    passed the file that prompted the new request. */
    for (auto& pending : this->syncQueue) {
        if (pending.type == type && pending.sourceId == sourceId) {
            if (completion) {
                pending.completions.push_back(std::move(completion));
            }
            return MC_OK;
        }
    }

    /* post before publishing the queue entry. the worker needs the same
    lock to take it, and a failed post must leave the queue empty. */
    if (this->syncQueue.empty() && this->state != StateIndexing) {
        const auto start = this->indexerDispatcher.StartWorker();
        if (start != MC_OK) {
            return start;
        }
        const auto post = this->indexerDispatcher.Post([this] { this->RunScans(); });
        if (post != MC_OK) {
            return post;
        }
        this->state = StateIdle;
    }

    SyncContext next {
        .type = type,
        .sourceId = sourceId,
        .completions = {},
    };
    if (completion) {
        next.completions.push_back(std::move(completion));
    }
    this->syncQueue.push_back(std::move(next));
    return MC_OK;
}

mc_result Indexer::SetPaths(const char* const* paths, size_t count) {
    std::vector<std::string> updated;
    updated.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        auto normalizedPath = NormalizeDir(paths[i]);
        if (std::ranges::find(updated, normalizedPath) == updated.end()) {
            updated.push_back(std::move(normalizedPath));
        }
    }
    std::lock_guard lock(this->stateMutex);
    return this->SavePathsLocked(std::move(updated));
}

mc_result Indexer::AddPath(const std::string& path) {
    std::lock_guard lock(this->stateMutex);
    auto updated = this->paths;
    auto normalizedPath = NormalizeDir(path);
    if (std::ranges::find(updated, normalizedPath) == updated.end()) {
        updated.push_back(std::move(normalizedPath));
    }
    return this->SavePathsLocked(std::move(updated));
}

mc_result Indexer::RemovePath(const std::string& path) {
    std::lock_guard lock(this->stateMutex);
    auto updated = this->paths;
    std::erase(updated, NormalizeDir(path));
    return this->SavePathsLocked(std::move(updated));
}

mc_result Indexer::SavePathsLocked(std::vector<std::string> updated) {
    /* never wait for a scan's write transaction on the context thread. */
    db::Connection connection;
    const auto failure = [&] {
        return connection.IsBusy() ? MC_ERROR_BUSY : MC_ERROR_IO;
    };
    const auto opened = this->library.OpenIndexerDatabase(connection, db::Connection::NoWait);
    if (opened != MC_OK) {
        return opened;
    }
    try {
        db::ScopedTransaction transaction(connection);
        /* another process can change the roots even when this edit looks like a no-op. */
        IndexerPathsQuery current;
        if (!current.Run(connection)) {
            return failure();
        }
        std::vector<std::string> stored;
        for (const auto& [id, path] : current.GetResult()) {
            stored.push_back(path);
        }
        if (!std::ranges::is_permutation(this->paths, stored)) {
            this->paths.swap(stored);
            this->hasPaths = !this->paths.empty();
            return MC_ERROR_STALE_SNAPSHOT;
        }
        if (std::ranges::is_permutation(this->paths, updated)) {
            return MC_OK;
        }
        SaveIndexerPathsQuery save(this->paths, updated);
        if (!save.Run(connection)) {
            return failure();
        }

        /* the worker cannot take the scan until the edit commits. on failure
        discard only work added by this edit, leaving earlier requests intact. */
        const auto pending = this->syncQueue.size();
        const auto accepted = this->QueueScanLocked(MC_INDEXER_SCAN_ALL, AllSources);
        if (accepted != MC_OK) {
            return accepted;
        }
        if (!transaction.Commit()) {
            if (this->syncQueue.size() > pending) {
                this->syncQueue.pop_back();
            }
            return failure();
        }
        this->paths.swap(updated);
        this->hasPaths = !this->paths.empty();
        return MC_OK;
    }
    catch (const std::runtime_error&) {
        return failure();
    }
}

mc_result Indexer::Synchronize(const SyncContext& context) {
    if (this->Bail()) {
        return MC_ERROR_CANCELLED;
    }
    mc_result result = MC_OK;

    const auto sourceId = context.sourceId;
    if (context.type == MC_INDEXER_REBUILD) {
        LocalLibraryService::InvalidateTrackMetadata(this->dbConnection);

        /* for sources with stable ids: just nuke all of the records and allow
        a rebuild from scratch; things like playlists will remain intact.
        this ensures tracks that should be removed, are */
        for (auto source: sources) {
            if (source->HasStableIds()) {
                this->RemoveAll(source.get());
            }
        }
    }

    std::vector<std::string> paths;
    std::vector<int64_t> pathIds;

    IndexerPathsQuery readPaths;
    if (!readPaths.Run(this->dbConnection)) {
        throw std::runtime_error("could not read indexer paths");
    }
    for (const auto& [id, path] : readPaths.GetResult()) {
        std::error_code error;
        if (std::filesystem::exists(sdk::fs::pathFromUtf8(path), error)) {
            paths.push_back(path);
            pathIds.push_back(id);
        }
    }

    this->FinishBatch();

    /* refresh sources */
    for (auto it : this->sources) {
        if (this->Bail()) {
            break;
        }

        if (sourceId != AllSources && sourceId != it->SourceId()) {
            continue; /* asked to scan a specific source, and this isn't it. */
        }

        /* reset provider interruption before publishing its active lifetime.
        cancellation during this callback prevents Scan from starting. */
        bool runSource;
        {
            std::lock_guard lifecycle(this->sourceLifecycleMutex);
            it->OnBeforeScan();
            std::lock_guard lock(this->stateMutex);
            runSource = !this->Bail();
            if (runSource) {
                this->currentSource = it;
            }
        }
        if (!runSource) {
            it->OnAfterScan();
            break;
        }
        const auto decision = this->SyncSource(it.get(), paths);
        this->FinishBatch(decision == MC_INDEXER_SCAN_COMMIT && !this->Bail());
        {
            std::lock_guard lock(this->stateMutex);
            this->currentSource.reset();
        }

        if (decision != MC_INDEXER_SCAN_COMMIT) {
            result = MC_ERROR_PLUGIN;
        }
        if (sourceId != AllSources) {
            break; /* done with the one we were asked to scan */
        }
    }

    /* process local files */
    if (sourceId == AllSources) {
        if (this->logFile.is_open()) {
            this->logFile << "\n\nSYNCING LOCAL FILES:\n";
        }
        this->ScanFiles(paths, pathIds);
    }
    return result;
}

void Indexer::FinalizeSync(const SyncContext& context, bool removeMissingFiles) {
    /* remove undesired entries from db (files themselves will remain) */
    musik::debug::info(TAG, "cleanup 1/2");

    if (context.sourceId == AllSources && !this->Bail()) {
        this->SyncDelete(removeMissingFiles);
    }

    /* cleanup -- remove stale artists, albums, genres, etc */
    musik::debug::info(TAG, "cleanup 2/2");

    if (!this->Bail()) {
        this->SyncCleanup();
    }

    /* optimize and sort */
    musik::debug::info(TAG, "optimizing");

    if (!this->Bail()) {
        this->SyncOptimize();
    }

    /* run analyzers. */
    if (!this->Bail()) {
        this->RunAnalyzers();
    }

}

bool Indexer::ReadTags(mc_indexer_track_metadata& track) {
    const auto extension = track.GetString("extension");
    const auto file = track.GetString("filename");
    for (const auto& reader : this->tagReaders) {
        try {
            if (reader->CanRead(extension.c_str()) && reader->Read(file, track)) {
                return true;
            }
        }
        catch (...) {
            /* a damaged tag should not prevent the next reader from trying the file. */
        }
    }
    return false;
}

void Indexer::IncrementTracksScanned(int delta) {
    /* progress is reported as an int; saturate rather than wrapping on long scans. */
    const auto add = [delta](int value) {
        return static_cast<int>(std::min<int64_t>(std::numeric_limits<int>::max(),
            static_cast<int64_t>(value) + delta));
    };
    this->incrementalUrisScanned = add(this->incrementalUrisScanned);
    this->totalUrisScanned = add(this->totalUrisScanned);

    const int interval = prefs->GetInt(
        prefs::keys::IndexerTransactionInterval, TRANSACTION_INTERVAL);

    const auto now = std::chrono::steady_clock::now();
    if (this->incrementalUrisScanned >= std::max(1, interval) || now - this->lastBatchCommit >= MAX_BATCH_DURATION) {
        this->FinishBatch();
        this->lastBatchCommit = now;
        this->Publish(MC_INDEXER_PROGRESS);
        this->incrementalUrisScanned = 0;
    }
}

void Indexer::ScanFiles(const std::vector<std::string>& paths, const std::vector<int64_t>& pathIds) {
    const int threads = std::clamp(this->prefs->GetInt(prefs::keys::IndexerThreadCount, DEFAULT_MAX_THREADS), 1, 32);
    const size_t writeBatchSize = std::clamp(this->prefs->GetInt(
        prefs::keys::IndexerTransactionInterval, TRANSACTION_INTERVAL), 1, 1024);
    std::vector<mc_indexer_track_metadata> files;
    files.reserve(threads);
    std::optional<asio::thread_pool> readers;
    if (threads > 1) {
        readers.emplace(threads);
    }
    std::vector<mc_indexer_track_metadata> ready;
    ready.reserve(writeBatchSize);
    size_t artworkBytes = 0;

    auto save = [&] {
        for (auto& track : ready) {
            if (this->Bail()) {
                break;
            }
            this->BeginBatch();
            if (!track.Save(this->dbConnection, this->libraryPath, this->newThumbnails)) {
                throw std::runtime_error("could not save indexed track");
            }
            this->IncrementTracksScanned();
        }
        this->FinishBatch();
        ready.clear();
        artworkBytes = 0;
    };

    auto readTags = [&] {
        /* No SQLite writer is held while tag readers open files. Collect enough
        finished records for a transaction, or write sooner for large artwork. */
        const auto read = [this](auto& track) {
            return !this->Bail() && this->ReadTags(track);
        };
        std::vector<std::future<bool>> results;
        if (readers) {
            results.reserve(files.size());
            for (auto& track : files) {
                std::packaged_task<bool()> task([read, &track] { return read(track); });
                results.push_back(asio::post(*readers, std::move(task)));
            }
        }

        for (size_t i = 0; i < files.size(); ++i) {
            auto& track = files[i];
            const bool loaded = readers ? results[i].get() : read(track);
            if (loaded) {
                artworkBytes += track.thumbnail.size();
                ready.push_back(std::move(track));
                if (ready.size() == writeBatchSize || artworkBytes >= 8 * 1024 * 1024) {
                    save();
                }
            }
            else {
                this->IncrementTracksScanned();
            }
        }
        files.clear();
    };

    for (size_t i = 0; i < paths.size() && !this->Bail(); ++i) {
        const auto pathId = std::to_string(pathIds[i]);
        std::error_code error;
        const auto root = sdk::fs::pathFromUtf8(paths[i]);
        std::vector<std::filesystem::path> parents { std::filesystem::canonical(root, error) };
        const auto options = std::filesystem::directory_options::skip_permission_denied |
            std::filesystem::directory_options::follow_directory_symlink;
        std::filesystem::recursive_directory_iterator entry(root, options, error), end;
        while (!error && entry != end && !this->Bail()) {
            const auto file = entry->path();
            std::error_code status;
            if (entry->is_directory(status)) {
                parents.resize(entry.depth() + 1);
                auto target = parents.back() / file.filename();
                if (entry->is_symlink(status)) {
                    target = std::filesystem::canonical(file, status);
                    if (status || std::find(parents.begin(), parents.end(), target) != parents.end()) {
                        entry.disable_recursion_pending();
                    }
                }
                parents.push_back(std::move(target));
            }
            else if (entry->is_regular_file(status)) {
                const auto extension = pathToUtf8(file.extension());
                if (std::any_of(this->tagReaders.begin(), this->tagReaders.end(),
                    [&](const auto& reader) { return reader->CanRead(extension.c_str()); }))
                {
                    mc_indexer_track_metadata track;
                    if (track.NeedsToBeIndexed(file, this->dbConnection, this->refreshMetadata)) {
                        track.SetValue("path_id", pathId.c_str());
                        files.push_back(std::move(track));
                        if (files.size() == static_cast<size_t>(threads)) {
                            readTags();
                        }
                    }
                    else {
                        this->IncrementTracksScanned();
                    }
                }
            }
            entry.increment(error);
        }
        readTags();
        save();
    }
}

mc_indexer_scan_decision Indexer::SyncSource(
    musik::core::plugin::IndexerSource* source,
    const std::vector<std::string>& paths)
{
    debug::info(TAG, u8fmt("indexer source %d running...", source->SourceId()));

    if (source->SourceId() == 0) {
        return MC_INDEXER_SCAN_ROLLBACK;
    }

    /* only commit if explicitly succeeded */
    mc_indexer_scan_decision result = MC_INDEXER_SCAN_ROLLBACK;

    try {
        std::vector<const char*> pathNames;
        pathNames.reserve(paths.size());
        for (const auto& path : paths) {
            pathNames.push_back(path.c_str());
        }
        result = source->Scan(pathNames.data(), static_cast<unsigned>(pathNames.size()));

        /* finally, allow the source to update metadata for any tracks that it
        previously indexed, if it needs to. */
        {
            if (result == MC_INDEXER_SCAN_COMMIT && !this->Bail() && source->NeedsTrackScan()) {
                db::Statement tracks(
                    "SELECT id, filename, external_id, filetime FROM tracks WHERE source_id=? AND id>? ORDER BY id LIMIT 1",
                    this->dbConnection);
                int64_t previousId = 0;
                while (!this->Bail()) {
                    tracks.BindInt32(0, source->SourceId());
                    tracks.BindInt64(1, previousId);
                    if (tracks.Step() != db::Row) {
                        break;
                    }
                    previousId = tracks.ColumnInt64(0);
                    if (this->logFile.is_open()) {
                        this->logFile << "    - " << tracks.ColumnText(1) << '\n';
                    }
                    const std::string externalId = tracks.ColumnText(2);
                    const int64_t lastModified = tracks.ColumnInt64(3);
                    /* release the read statement before plugin i/o or writes.
                    keyset traversal also permits removing the current track. */
                    tracks.ResetAndUnbind();
                    source->ScanTrack(externalId.c_str(), lastModified);
                    if (!this->Bail() && !source->Failed() && this->trackTransaction &&
                        std::chrono::steady_clock::now() - this->lastBatchCommit >= MAX_BATCH_DURATION)
                    {
                        if (this->CommitProgress(source, 0) != MC_OK) {
                            result = MC_INDEXER_SCAN_ROLLBACK;
                            break;
                        }
                    }
                }
            }
        }

        debug::info(TAG, u8fmt("indexer source %d finished", source->SourceId()));
    }
    catch (...) {
        result = MC_INDEXER_SCAN_ROLLBACK;
        debug::error(TAG, u8fmt("indexer source %d crashed", source->SourceId()));
    }

    if (this->Bail()) {
        source->Abort();
        result = MC_INDEXER_SCAN_ROLLBACK;
    }

    source->OnAfterScan();

    if (source->Failed()) {
        result = MC_INDEXER_SCAN_ROLLBACK;
    }

    return result;
}

void Indexer::RunScans() {
    while (true) {
        SyncContext context;
        /* a new scan scheduled after cancellation must not inherit the cancelled flag. */
        {
            std::lock_guard lock(this->stateMutex);
            if (this->shuttingDown || this->syncQueue.empty()) {
                return;
            }
            context = std::move(this->syncQueue.front());
            this->syncQueue.pop_front();
            this->scanVersion.Advance();
            this->cancelRequested = false;
            this->state = StateIndexing;
        }
        this->incrementalUrisScanned = 0;
        this->totalUrisScanned = 0;
        this->Publish(MC_INDEXER_STARTED);

        const auto opened = this->library.OpenIndexerDatabase(this->dbConnection);
        if (opened != MC_OK) {
            musik::debug::warning(TAG, "could not open library for indexing");
            this->CompleteScan(context, opened);
            continue;
        }

        mc_result result = MC_OK;
        const auto previousErrors = this->dbConnection.ErrorCount();
        try {
            const bool removeMissingFiles = context.sourceId == AllSources && this->library.ShouldRemoveMissingFiles();
            std::filesystem::create_directories(sdk::fs::pathFromUtf8(this->libraryPath) / "thumbs");
            this->BeginBatch();

            /* Earlier batches may have committed file times before a later
            metadata write failed. Pending migrations revisit those tracks too. */
            this->refreshMetadata = false;
            if (context.sourceId == AllSources) {
                library::query::MigrationScanQuery pending;
                this->refreshMetadata = pending.Run(this->dbConnection) && pending.IsPending();
            }

            result = this->Synchronize(context);
            this->FinalizeSync(context, removeMissingFiles);

            /* Retire the requirement in the final transaction only when all scan
            writes and earlier commits succeeded, including writes from workers. */
            if (result == MC_OK && !this->Bail() && this->refreshMetadata) {
                if (this->dbConnection.ErrorCount() == previousErrors) {
                    library::query::MigrationScanQuery completed(library::query::MigrationScanQuery::Operation::Complete);
                    if (!completed.Run(this->dbConnection)) {
                        result = MC_ERROR_IO;
                        musik::debug::warning(TAG, "could not clear pending migration scan");
                    }
                }
                else {
                    musik::debug::warning(TAG, "library writes failed during indexing");
                }
            }
            this->FinishBatch();
        }
        catch (const std::exception& error) {
            this->FinishBatch(false);
            result = MC_ERROR_IO;
            musik::debug::warning(TAG, error.what());
        }
        if (this->dbConnection.ErrorCount() != previousErrors) {
            result = MC_ERROR_IO;
        }
        musik::contract::Assert(this->dbConnection.Close() == db::Okay, "could not close the indexer database");
        this->CompleteScan(context, result);
    }
}

void Indexer::Publish(mc_indexer_event_type type, mc_result result) noexcept {
    mc_indexer_event event = MC_INDEXER_EVENT_DEFAULT;
    event.type = type;
    if (type == MC_INDEXER_FAILED) {
        event.payload.result = result;
    }
    else {
        event.payload.updates = this->totalUrisScanned;
    }
    /* a missed progress sample is harmless. unwinding past a start or
    terminal event would strand the scan or skip its completion. */
    try {
        this->Events.Publish(event);
    }
    catch (const std::bad_alloc&) {
        musik::contract::Assert(type == MC_INDEXER_PROGRESS, "could not deliver required indexer event");
    }
    catch (...) {
        musik::contract::Assert(false, "unexpected exception delivering indexer event");
    }
}

void Indexer::CompleteScan(const SyncContext& context, mc_result result) {
    {
        std::lock_guard lock(this->stateMutex);
        if (this->Bail()) {
            result = MC_ERROR_CANCELLED;
        }
        this->cancelRequested = false;
        if (!this->shuttingDown) {
            this->state = StateIdle;
        }
    }
    /* retire the scan before callbacks can cancel or schedule again. */
    this->Publish(MC_INDEXER_PROGRESS);
    if (result == MC_ERROR_CANCELLED) {
        this->Publish(MC_INDEXER_CANCELLED);
    }
    else if (result != MC_OK) {
        this->Publish(MC_INDEXER_FAILED, result);
    }
    else {
        this->Publish(MC_INDEXER_FINISHED);
    }
    context.Complete(result);
}

void Indexer::SyncDelete(bool removeMissingFiles) {
    ReconcileIndexerPathsQuery reconcile;
    if (!reconcile.Run(this->dbConnection)) {
        throw std::runtime_error("could not reconcile indexed tracks with indexer paths");
    }

    /* remove files that are no longer on the filesystem. */

    if (removeMissingFiles) {
        db::Statement stmtRemove("DELETE FROM tracks WHERE id=?", this->dbConnection);

        db::Statement allTracks(
            "SELECT t.id, t.filename "
            "FROM tracks t "
            "WHERE source_id == 0", /* musik::core::plugin::IndexerSources delete their own tracks */
            this->dbConnection);

        while (allTracks.Step() == db::Row && !this->Bail()) {
            bool remove = false;
            std::string fn = allTracks.ColumnText(1);

            try {
                std::fs::path file(musik::core::sdk::fs::pathFromUtf8(fn));
                if (!std::fs::exists(file)) {
                    remove = true;
                }
            }
            catch (...) {
            }

            if (remove) {
                stmtRemove.BindInt64(0, allTracks.ColumnInt64(0));
                stmtRemove.Step();
                stmtRemove.Reset();
            }
        }
    }
}

void Indexer::SyncCleanup() {
    /* remove old artists */
    this->dbConnection.Execute("DELETE FROM track_artists WHERE track_id NOT IN (SELECT id FROM tracks)");
    this->dbConnection.Execute("DELETE FROM artists WHERE id NOT IN (SELECT DISTINCT(visual_artist_id) FROM tracks) AND id NOT IN (SELECT DISTINCT(album_artist_id) FROM tracks) AND id NOT IN (SELECT DISTINCT(artist_id) FROM track_artists)");

    /* remove old genres */
    this->dbConnection.Execute("DELETE FROM track_genres WHERE track_id NOT IN (SELECT id FROM tracks)");
    this->dbConnection.Execute("DELETE FROM genres WHERE id NOT IN (SELECT DISTINCT(visual_genre_id) FROM tracks) AND id NOT IN (SELECT DISTINCT(genre_id) FROM track_genres)");

    /* remove old albums */
    this->dbConnection.Execute("DELETE FROM albums WHERE id NOT IN (SELECT DISTINCT(album_id) FROM tracks)");

    /* orphaned metadata */
    this->dbConnection.Execute("DELETE FROM track_meta WHERE track_id NOT IN (SELECT id FROM tracks)");
    this->dbConnection.Execute("DELETE FROM meta_values WHERE id NOT IN (SELECT DISTINCT(meta_value_id) FROM track_meta)");
    this->dbConnection.Execute("DELETE FROM meta_keys WHERE id NOT IN (SELECT DISTINCT(meta_key_id) FROM meta_values)");

    /* orphaned replay gain and directories */
    this->dbConnection.Execute("DELETE FROM replay_gain WHERE track_id NOT IN (SELECT id FROM tracks)");
    this->dbConnection.Execute("DELETE FROM directories WHERE id NOT IN (SELECT DISTINCT directory_id FROM tracks)");

    /* NOTE: we used to remove orphaned local library tracks here, but we don't anymore because
    the indexer generates stable external ids by hashing various file and metadata fields */

    /* orphaned playlist tracks from source plugins that do not have stable
    ids need to be cleaned up. */
    for (auto source : this->sources) {
        if (!source->HasStableIds()) {
            std::string query =
                "DELETE FROM playlist_tracks "
                "WHERE source_id=? AND track_external_id NOT IN ( "
                "  SELECT DISTINCT external_id "
                "  FROM tracks "
                "  WHERE source_id == ?)";

            db::Statement stmt(query.c_str(), this->dbConnection);
            stmt.BindInt32(0, source->SourceId());
            stmt.BindInt32(1, source->SourceId());
            stmt.Step();
        }
    }

    query::CompactPlaylistPositions(this->dbConnection);
}

void Indexer::GetPaths(std::vector<std::string>& paths) {
    std::lock_guard lock(this->stateMutex);
    paths = this->paths;
}

static int optimize(
    musik::core::db::Connection &connection,
    std::string singular,
    std::string plural)
{

    std::string outer = u8fmt(
        "SELECT id, sort_order, lower(trim(name)) AS %s FROM %s ORDER BY %s",
        singular.c_str(), plural.c_str(), singular.c_str());

    db::Statement outerStmt(outer.c_str(), connection);

    std::string inner = u8fmt("UPDATE %s SET sort_order=? WHERE id=?", plural.c_str());
    db::Statement innerStmt(inner.c_str(), connection);

    int count = 0;
    while (outerStmt.Step() == db::Row) {
        if (outerStmt.IsNull(1) || outerStmt.ColumnInt64(1) != count) {
            innerStmt.BindInt32(0, count);
            innerStmt.BindInt64(1, outerStmt.ColumnInt64(0));
            innerStmt.Step();
            innerStmt.Reset();
        }
        ++count;
    }

    std::this_thread::yield();

    return count;
}

void Indexer::SyncOptimize() {
    db::ScopedTransaction transaction(this->dbConnection);
    optimize(this->dbConnection, "genre", "genres");
    optimize(this->dbConnection, "artist", "artists");
    optimize(this->dbConnection, "album", "albums");
    if (!transaction.Commit()) {
        throw std::runtime_error("could not commit library sort order");
    }
}

void Indexer::RunAnalyzers() {
    const auto analyzers = plugin::Analyzer::CreateAll();
    if (analyzers.empty()) {
        return;
    }

    int64_t trackId = 0;
    db::Statement getNextTrack(
        "SELECT id FROM tracks WHERE id>? ORDER BY id LIMIT 1",
        this->dbConnection);
    getNextTrack.BindInt64(0, trackId);

    while (getNextTrack.Step() == db::Row) {
        trackId = getNextTrack.ColumnInt64(0);
        getNextTrack.ResetAndUnbind();

        mc_indexer_track_metadata track(trackId);
        db::Statement metadata(tracks::kAllMetadataQueryById.c_str(), this->dbConnection);
        metadata.BindInt64(0, trackId);
        if (metadata.Step() == db::Row) {
            tracks::ParseFullTrackMetadata(track, metadata);
            metadata.ResetAndUnbind();
            std::vector<plugin::Analyzer*> running;
            for (const auto& analyzer : analyzers) {
                if (analyzer->Begin(track)) {
                    running.push_back(analyzer.get());
                }
            }

            bool decoded = false;
            auto stream = audio::Stream::Create(2048, 2.0, StreamFlags::NoDSP);
            {
                std::lock_guard lock(this->stateMutex);
                if (!this->Bail() && !running.empty()) {
                    this->analysisStream = stream;
                }
            }
            if (this->Bail() && stream) {
                stream->Interrupt();
            }
            if (!running.empty() && stream && !this->Bail() && stream->OpenStream(track.GetString(constants::Track::FILENAME), nullptr)) {
                audio::Buffer* buffer = nullptr;
                while (!this->Bail() && !running.empty() && (buffer = stream->GetNextProcessedOutputBuffer())) {
                    std::erase_if(running, [&](plugin::Analyzer* analyzer) {
                        return !analyzer->Process(*buffer, track);
                    });
                    /* analyzers consume each slice synchronously, so the next
                    decode can reuse the same bounded pool. */
                    stream->RecycleBuffer(buffer);
                }
                decoded = !this->Bail() && stream->Eof() && stream->DecodeStatus() == MC_OK;
            }

            {
                std::lock_guard lock(this->stateMutex);
                this->analysisStream.reset();
            }

            /* analyzers share one track record. if any fails, discard every
            analyzer's edits for this track so partial results are not saved. */
            const bool commit = decoded && !this->Bail() && running.size() == analyzers.size();
            bool success = commit;
            for (const auto& analyzer : analyzers) {
                if (!analyzer->Finish(track, commit)) {
                    success = false;
                }
            }
            if (success) {
                /* serialize the final save with cancellation admission so a
                cancelled scan cannot persist analyzer results afterward. */
                std::lock_guard lock(this->stateMutex);
                if (!this->Bail()) {
                    this->BeginBatch();
                    if (!track.Save(this->dbConnection, this->libraryPath, this->newThumbnails)) {
                        throw std::runtime_error("could not save analyzed track");
                    }
                    this->FinishBatch();
                }
            }
        }

        if (this->Bail()) {
            return;
        }
        getNextTrack.BindInt64(0, trackId);
    }
}

void Indexer::BeginBatch() {
    if (!this->trackTransaction) {
        this->trackTransaction.emplace(this->dbConnection);
        this->lastBatchCommit = std::chrono::steady_clock::now();
    }
}

void Indexer::FinishBatch(bool commit) {
    if (!this->trackTransaction) {
        return;
    }
    const bool committed = commit && this->trackTransaction->Commit();
    this->trackTransaction.reset();
    if (!committed) {
        for (const auto& file : this->newThumbnails) {
            std::error_code error;
            std::filesystem::remove(file, error);
            if (error) {
                debug::warning(TAG, "could not remove rolled-back thumbnail " + pathToUtf8(file));
            }
        }
    }
    this->newThumbnails.clear();
}

bool Indexer::Save(musik::core::plugin::IndexerSource* source, mc_indexer_track_metadata& track, const char* externalId) {
    if (!source || source->SourceId() == 0 || !externalId || !*externalId) {
        return false;
    }
    track.SetValue(constants::Track::EXTERNAL_ID, externalId);
    track.SetValue(constants::Track::SOURCE_ID, std::to_string(source->SourceId()).c_str());
    this->BeginBatch();
    return track.Save(this->dbConnection, this->libraryPath, this->newThumbnails);
}

bool Indexer::RemoveByUri(musik::core::plugin::IndexerSource* source, const char* uri) {
    if (!source || source->SourceId() == 0) {
        return false;
    }

    if (!uri || strlen(uri) == 0) {
        return false;
    }

    this->BeginBatch();
    db::Statement stmt(
        "DELETE FROM tracks WHERE source_id=? AND filename=?",
        this->dbConnection);

    stmt.BindInt32(0, source->SourceId());
    stmt.BindText(1, uri);

    return (stmt.Step() == db::Done);
}

bool Indexer::RemoveByExternalId(musik::core::plugin::IndexerSource* source, const char* id) {
    if (!source || source->SourceId() == 0) {
        return false;
    }

    if (!id || strlen(id) == 0) {
        return false;
    }

    this->BeginBatch();
    db::Statement stmt(
        "DELETE FROM tracks WHERE source_id=? AND external_id=?",
        this->dbConnection);

    stmt.BindInt32(0, source->SourceId());
    stmt.BindText(1, id);

    return (stmt.Step() == db::Done);
}

int Indexer::RemoveAll(musik::core::plugin::IndexerSource* source) {
    if (!source) {
        return 0;
    }

    const auto id = source->SourceId();
    if (id != 0) {
        this->BeginBatch();
        return this->RemoveAllForSourceId(id);
    }
    return 0;
}

int Indexer::RemoveAllForSourceId(int sourceId) {
    db::Statement stmt("DELETE FROM tracks WHERE source_id=?", this->dbConnection);
    stmt.BindInt32(0, sourceId);
    if (stmt.Step() != db::Done) {
        return -1;
    }
    return dbConnection.LastModifiedRowCount();
}

mc_result Indexer::CommitProgress(musik::core::plugin::IndexerSource* source, unsigned updatedTracks) {
    if (!source || !this->currentSource || this->currentSource->SourceId() != source->SourceId()) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto errors = this->dbConnection.ErrorCount();
    const bool cancelled = this->Bail();
    this->FinishBatch(!cancelled && !source->Failed());
    this->lastBatchCommit = std::chrono::steady_clock::now();
    if (cancelled) {
        return MC_ERROR_CANCELLED;
    }
    if (source->Failed() || this->dbConnection.ErrorCount() != errors) {
        return MC_ERROR_IO;
    }

    if (updatedTracks) {
        this->IncrementTracksScanned(updatedTracks);
    }
    return MC_OK;
}

bool Indexer::GetLastModifiedTime(musik::core::plugin::IndexerSource* source, const char* externalId,
    int64_t& modified)
{
    if (source && externalId && strlen(externalId)) {
        db::Statement stmt("SELECT filetime FROM tracks t where source_id=? AND external_id=?", dbConnection);
        stmt.BindInt32(0, source->SourceId());
        stmt.BindText(1, externalId);
        const auto result = stmt.Step();
        if (result == db::Row) {
            modified = stmt.ColumnInt64(0);
            return true;
        }
        if (result != db::Done) {
            throw std::runtime_error("could not read indexer source modification time");
        }
    }

    return false;
}

bool Indexer::ScheduleRescan(musik::core::plugin::IndexerSource* source) {
    if (!source) {
        return false;
    }
    std::lock_guard lock(this->stateMutex);
    if (this->shuttingDown) {
        return false;
    }
    if (!this->sourcesActive) {
        this->pendingSourceRescans.insert(source);
        return true;
    }
    return this->QueueScanLocked(MC_INDEXER_SCAN_ALL, source->SourceId()) == MC_OK;
}

void Indexer::StartPendingSourceScans() {
    std::lock_guard lock(this->stateMutex);
    this->sourcesActive = true;
    for (auto* source : this->pendingSourceRescans) {
        if (this->QueueScanLocked(MC_INDEXER_SCAN_ALL, source->SourceId()) != MC_OK) {
            throw std::runtime_error("could not start pending indexer source scan");
        }
    }
    this->pendingSourceRescans.clear();
}

bool Indexer::Bail() noexcept {
    return this->cancelRequested ||
        this->state == StateStopping ||
        this->state == StateStopped;
}
