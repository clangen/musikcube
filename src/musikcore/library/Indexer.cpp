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
#include <stdexcept>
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
static FILE* logFile = nullptr;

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



static void openLogFile() {
    if (!logFile) {
        std::string path = GetDataDirectory() + "/indexer_log.txt";
#ifdef WIN32
        logFile = _wfopen(u8to16(path).c_str(), L"w");
#else
        logFile = fopen(path.c_str(), "w");
#endif
    }
}

static void closeLogFile() noexcept {
    if (logFile) {
        fclose(logFile);
        logFile = nullptr;
    }
}

Indexer::Indexer(const std::string& libraryPath, const std::string& dbFilename)
: state(StateStopped)
, incrementalUrisScanned(0)
, totalUrisScanned(0)
, prefs(Settings::ForComponent(prefs::components::Settings)) {
    if (prefs->GetBool(prefs::keys::IndexerLogEnabled, false) && !logFile) {
        openLogFile();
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

    this->dbFilename = dbFilename;
    this->libraryPath = libraryPath;

    db::Connection connection;
    if (connection.Open(this->dbFilename.c_str()) != db::Okay) {
        throw std::runtime_error("could not open the library for indexing");
    }
    std::set<int> sourceIds;
    for (const auto& source : this->sources) {
        if (!sourceIds.insert(source->SourceId()).second) {
            throw std::runtime_error("indexer source IDs must be unique");
        }
        this->sourceDescriptions.emplace_back(source->SourceId(), source->Label());
    }
    db::Statement stmt("SELECT path FROM paths ORDER BY id", connection);
    while (stmt.Step() == db::Row) {
        this->paths.push_back(stmt.ColumnText(0));
    }
}

Indexer::~Indexer() {
    this->Shutdown();
    closeLogFile();
}

void Indexer::Shutdown() {
    {
        std::lock_guard lock(this->stateMutex);
        if (this->shuttingDown) {
            return;
        }
        this->shuttingDown = true;
        this->pendingSourceRescans.clear();
        this->syncQueue.clear();
        this->state = StateStopping;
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
    this->indexerDispatcher.Shutdown();
    this->state = StateStopped;

    /* the registry unloads before the library is destroyed. release plugin
    instances now, after workers stop and while their code is still mapped. */
    this->sources.clear();
    this->tagReaders.clear();
}

void Indexer::Schedule(SyncType type) {
    this->Schedule(type, nullptr);
}

void Indexer::Cancel() {
    StateVersion scanVersion;
    {
        std::lock_guard lock(this->stateMutex);
        this->syncQueue.clear();
        scanVersion = this->scanVersion;
        if (this->state != StateIndexing || this->cancelRequested.exchange(true)) {
            return;
        }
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

bool Indexer::Schedule(SyncType type, musik::core::plugin::IndexerSource* source) {
    std::unique_lock<decltype(this->stateMutex)> lock(this->stateMutex);

    if (this->shuttingDown || (source && !this->sourcesActive)) {
        return false;
    }

    const int sourceId = source ? source->SourceId() : 0;
    for (const SyncContext& context : this->syncQueue) {
        if (context.type == type && context.sourceId == sourceId) {
            return true;
        }
    }

    const bool start = this->syncQueue.empty() && this->state != StateIndexing;
    this->syncQueue.push_back({ .type = type, .sourceId = sourceId });
    if (start) {
        if (this->indexerDispatcher.StartWorker() != MC_OK || this->indexerDispatcher.Post([this] { this->RunScans(); }) != MC_OK) {
            this->syncQueue.pop_back();
            return false;
        }
        this->state = StateIdle;
    }
    return true;
}

void Indexer::AddPath(const std::string& path) {
    Indexer::AddRemoveContext context;
    context.add = true;
    context.path = NormalizeDir(path);

    {
        std::unique_lock<decltype(this->stateMutex)> lock(this->stateMutex);

        if (std::find(this->paths.begin(), this->paths.end(), path) == this->paths.end()) {
            this->paths.push_back(path);
        }

        this->addRemoveQueue.push_back(context);
    }
}

void Indexer::RemovePath(const std::string& path) {
    Indexer::AddRemoveContext context;
    context.add = false;
    context.path = NormalizeDir(path);

    {
        std::unique_lock<decltype(this->stateMutex)> lock(this->stateMutex);

        auto it = std::find(this->paths.begin(), this->paths.end(), path);
        if (it != this->paths.end()) {
            this->paths.erase(it);
        }

        this->addRemoveQueue.push_back(context);
    }
}

void Indexer::Synchronize(const SyncContext& context) {
    if (this->Bail()) {
        return;
    }

    this->ProcessAddRemoveQueue();

    this->incrementalUrisScanned = 0;
    this->totalUrisScanned = 0;

    /* always remove tracks that no longer have a corresponding source */
    for (const auto id : this->GetOrphanedSourceIds()) {
        this->RemoveAllForSourceId(id);
    }

    auto type = context.type;
    const auto sourceId = context.sourceId;
    if (type == SyncType::Rebuild) {
        LocalLibraryService::InvalidateTrackMetadata(this->dbConnection);

        /* for sources with stable ids: just nuke all of the records and allow
        a rebuild from scratch; things like playlists will remain intact.
        this ensures tracks that should be removed, are */
        for (auto source: sources) {
            if (source->HasStableIds()) {
                this->RemoveAll(source.get());
            }
        }

        type = SyncType::All;
    }

    std::vector<std::string> paths;
    std::vector<int64_t> pathIds;

    /* resolve all the path and path ids (required for local files */
    db::Statement stmt("SELECT id, path FROM paths", this->dbConnection);

    while (stmt.Step() == db::Row) {
        try {
            const int64_t id = stmt.ColumnInt64(0);
            std::string path = stmt.ColumnText(1);
            std::fs::path dir(musik::core::sdk::fs::pathFromUtf8(path));

            if (std::fs::exists(dir)) {
                paths.push_back(path);
                pathIds.push_back(id);
            }
        }
        catch(...) {
        }
    }

    this->FinishBatch();

    /* refresh sources */
    for (auto it : this->sources) {
        if (this->Bail()) {
            break;
        }

        if (sourceId != 0 && sourceId != it->SourceId()) {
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

        if (sourceId != 0) {
            break; /* done with the one we were asked to scan */
        }
    }

    /* process local files */
    if (type != SyncType::Sources) {
        if (logFile) {
            fprintf(logFile, "\n\nSYNCING LOCAL FILES:\n");
        }

        this->ScanFiles(paths, pathIds);
    }
}

void Indexer::FinalizeSync(const SyncContext& context) {
    /* remove undesired entries from db (files themselves will remain) */
    musik::debug::info(TAG, "cleanup 1/2");

    const auto type = context.type;

    if (type != SyncType::Sources) {
        if (!this->Bail()) {
            this->SyncDelete();
        }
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
        this->Progress.Publish(this->totalUrisScanned);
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
                    if (logFile) {
                        fprintf(logFile, "    - %s\n", tracks.ColumnText(1));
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
    std::fs::path thumbPath(musik::core::sdk::fs::pathFromUtf8(this->libraryPath + "thumbs/"));

    if (!std::fs::exists(thumbPath)) {
        std::fs::create_directories(thumbPath);
    }

    while (true) {
        SyncContext context;
        /* selecting work and cancellation share one boundary: a later Schedule
        belongs to the next scan and must not inherit the cancelled flag. */
        {
            std::lock_guard lock(this->stateMutex);
            if (this->shuttingDown || this->syncQueue.empty()) {
                return;
            }
            context = this->syncQueue.front();
            this->syncQueue.pop_front();
            this->scanVersion.Advance();
            this->cancelRequested = false;
            this->state = StateIndexing;
        }
        this->incrementalUrisScanned = 0;
        this->totalUrisScanned = 0;
        this->Started.Publish();

        if (this->dbConnection.Open(this->dbFilename.c_str(), 0) != db::Okay) {
            musik::debug::warning(TAG, "could not open library for indexing");
            this->dbConnection.Close();
            this->CompleteScan();
            continue;
        }

        try {
            const auto previousErrors = this->dbConnection.ErrorCount();
            this->BeginBatch();

            /* Earlier batches may have committed file times before a later
            metadata write failed. Pending migrations revisit those tracks too. */
            this->refreshMetadata = false;
            if (context.type != SyncType::Sources && context.sourceId == 0) {
                library::query::MigrationScanQuery pending;
                this->refreshMetadata = pending.Run(this->dbConnection) && pending.IsPending();
            }

            this->Synchronize(context);
            this->FinalizeSync(context);

            /* Retire the requirement in the final transaction only when all scan
            writes and earlier commits succeeded, including writes from workers. */
            if (!this->Bail() && this->refreshMetadata) {
                if (this->dbConnection.ErrorCount() == previousErrors) {
                    library::query::MigrationScanQuery completed(library::query::MigrationScanQuery::Operation::Complete);
                    if (!completed.Run(this->dbConnection)) {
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
            musik::debug::warning(TAG, error.what());
        }
        this->dbConnection.Close();

        this->CompleteScan();

        musik::debug::info(TAG, "done!");
    }
}

void Indexer::CompleteScan() {
    bool cancelled;
    {
        std::lock_guard lock(this->stateMutex);
        if (this->state == StateStopping) {
            return;
        }
        cancelled = this->cancelRequested.exchange(false);
        this->state = StateIdle;
    }
    /* publish after retiring the scan, so callbacks may cancel or schedule
    again without changing the terminal outcome selected for this scan. */
    this->Progress.Publish(this->totalUrisScanned);
    if (cancelled) {
        this->Cancelled.Publish(this->totalUrisScanned);
    }
    else {
        this->Finished.Publish(this->totalUrisScanned);
    }
}

void Indexer::SyncDelete() {
    /* remove all tracks that no longer reference a valid path entry */

    this->dbConnection.Execute("DELETE FROM tracks WHERE source_id == 0 AND path_id NOT IN (SELECT id FROM paths)");

    /* remove files that are no longer on the filesystem. */

    if (prefs->GetBool(prefs::keys::RemoveMissingFiles, true)) {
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
                stmtRemove.BindInt32(0, allTracks.ColumnInt32(0));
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
    std::unique_lock<decltype(this->stateMutex)> lock(this->stateMutex);
    std::copy(this->paths.begin(), this->paths.end(), std::back_inserter(paths));
}

std::set<int> Indexer::GetOrphanedSourceIds() {
    /* build a list of source ids: `(x, y, z)` */
    std::string group = "(0"; /* 0 is the built-in source, it's always valid */
    for (size_t i = 0; i < this->sources.size(); i++) {
        group += "," + std::to_string(this->sources.at(i)->SourceId());
    }
    group += ")";

    std::string query =
        "SELECT DISTINCT source_id "
        "FROM tracks "
        "WHERE source_id NOT IN " + group;

    std::set<int> result;
    db::Statement stmt(query.c_str(), this->dbConnection);
    while (stmt.Step() == db::Row) {
        result.insert(stmt.ColumnInt32(0));
    }
    return result;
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

void Indexer::ProcessAddRemoveQueue() {
    std::unique_lock<decltype(this->stateMutex)> lock(this->stateMutex);
    while (!this->addRemoveQueue.empty()) {
        AddRemoveContext context = this->addRemoveQueue.front();

        if (context.add) { /* insert new paths */
            db::Statement stmt("SELECT id FROM paths WHERE path=?", this->dbConnection);
            stmt.BindText(0, context.path);

            if (stmt.Step() != db::Row) {
                db::Statement insertPath("INSERT INTO paths (path) VALUES (?)", this->dbConnection);
                insertPath.BindText(0, context.path);
                insertPath.Step();
            }
        }
        else { /* remove old ones */
            db::Statement stmt("DELETE FROM paths WHERE path=?", this->dbConnection);
            stmt.BindText(0, context.path);
            stmt.Step();
        }

        this->addRemoveQueue.pop_front();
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
    {
        std::lock_guard lock(this->stateMutex);
        if (this->shuttingDown) {
            return false;
        }
        if (!this->sourcesActive) {
            this->pendingSourceRescans.insert(source);
            return true;
        }
    }
    return this->Schedule(SyncType::Sources, source);
}

void Indexer::StartPendingSourceScans() {
    std::set<musik::core::plugin::IndexerSource*> pending;
    {
        std::lock_guard lock(this->stateMutex);
        this->sourcesActive = true;
        pending.swap(this->pendingSourceRescans);
    }
    for (auto* source : pending) {
        this->Schedule(SyncType::Sources, source);
    }
}

bool Indexer::Bail() noexcept {
    return this->cancelRequested ||
        this->state == StateStopping ||
        this->state == StateStopped;
}
