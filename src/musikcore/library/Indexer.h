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

#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/db/Connection.h>
#include <musikcore/indexer.h>
#include <musikcore/plugin/indexer.h>

#include <musikcore/subscriptions.hpp>
#include <cstdint>
#include <utility>
#include <musikcore/support/Settings.h>
#include <musikcore/db/ScopedTransaction.h>
#include <musikcore/runtime/Dispatcher.h>
#include <optional>

#include <filesystem>
#include <fstream>
#include <thread>
#include <condition_variable>
#include <deque>
#include <vector>
#include <atomic>
#include <set>
#include <map>
#include <chrono>

namespace musik { namespace core {

    namespace audio {
        class Stream;
    }

    namespace library {
        class LocalLibraryService;
    }

    namespace plugin {
        class IndexerSource;
        class TagReader;
    }

    /* owns the local library's indexing worker and provider sources. callers
    schedule work here and observe progress through its notifications; remote
    libraries have no indexer. */
    class Indexer final {
        public:
            enum State {
                StateIdle = 0,
                StateIndexing = 1,
                StateStopping = 2,
                StateStopped = 3
            };

            Indexer(library::LocalLibraryService& library, std::atomic<bool>& hasPaths);

            Indexer(const Indexer&) = delete;

            ~Indexer();

            mc_result AddPath(const std::string& path);
            mc_result RemovePath(const std::string& path);
            void GetPaths(std::vector<std::string>& paths);
            mc_result SetPaths(const char* const* paths, size_t count);
            mc_result Schedule(mc_indexer_scan type, runtime::Dispatcher::Completion completion = {});
            void Cancel();
            void Shutdown();

            State GetState() noexcept {
                return this->state;
            }

            bool RemoveByUri(musik::core::plugin::IndexerSource* source, const char* uri);
            bool RemoveByExternalId(musik::core::plugin::IndexerSource* source, const char* id);
            int RemoveAll(musik::core::plugin::IndexerSource* source);
            mc_result CommitProgress(musik::core::plugin::IndexerSource* source, unsigned updatedTracks);
            bool GetLastModifiedTime(musik::core::plugin::IndexerSource* source, const char* id, int64_t& modified);

            bool Save(
                musik::core::plugin::IndexerSource* source,
                mc_indexer_track_metadata& store,
                const char* externalId = "");

            bool ScheduleRescan(musik::core::plugin::IndexerSource* source);
            void StartPendingSourceScans();
            std::vector<std::pair<int32_t, std::string>> GetSources() const { return this->sourceDescriptions; }

            /* published on the scan worker before the corresponding requests complete. */
            api::Subscriptions<const mc_indexer_event&> Events;

        private:
            static constexpr int AllSources = 0;

            struct SyncContext {
                mc_indexer_scan type;
                int sourceId;
                std::vector<runtime::Dispatcher::Completion> completions;

                void Complete(mc_result result) const {
                    for (const auto& complete : this->completions) {
                        complete(result);
                    }
                }
            };

            typedef std::vector<std::shared_ptr<
                musik::core::plugin::TagReader>> TagReaderList;

            typedef std::vector<std::shared_ptr<
                musik::core::plugin::IndexerSource>> IndexerSourceList;

            void RunScans();
            void CompleteScan(const SyncContext& context, mc_result result);
            void Publish(mc_indexer_event_type type, mc_result result = MC_OK) noexcept;
            void InterruptSource(const std::shared_ptr<musik::core::plugin::IndexerSource>& source, StateVersion scanVersion);

            mc_result Synchronize(const SyncContext& context);

            void FinalizeSync(const SyncContext& context, bool removeMissingFiles);

            void SyncDelete(bool removeMissingFiles);
            void SyncCleanup();

            mc_indexer_scan_decision SyncSource(
                musik::core::plugin::IndexerSource* source,
                const std::vector<std::string>& paths);

            mc_result SavePathsLocked(std::vector<std::string> updated);
            void SyncOptimize();
            void RunAnalyzers();
            int RemoveAllForSourceId(int sourceId);

            mc_result QueueScanLocked(mc_indexer_scan type, int sourceId, runtime::Dispatcher::Completion completion = {});
            void IncrementTracksScanned(int delta = 1);

            void ScanFiles(const std::vector<std::string>& paths, const std::vector<int64_t>& pathIds);
            bool ReadTags(mc_indexer_track_metadata& track);
            bool Bail() noexcept;
            void BeginBatch();
            void FinishBatch(bool commit = true);

            db::Connection dbConnection;
            std::string libraryPath;
            std::vector<std::pair<int32_t, std::string>> sourceDescriptions;
            const library::LocalLibraryService& library;
            std::atomic<bool>& hasPaths;
            std::atomic<State> state;
            std::atomic<bool> cancelRequested { false };
            std::mutex stateMutex;
            bool shuttingDown { false };
            bool sourcesActive { false };
            std::set<musik::core::plugin::IndexerSource*> pendingSourceRescans;
            std::recursive_mutex sourceLifecycleMutex;
            /* advances at the start of a scan so a delayed interrupt cannot stop its successor. */
            StateVersion scanVersion {};
            runtime::Dispatcher indexerDispatcher{"indexer"};
            int incrementalUrisScanned = 0;
            int totalUrisScanned = 0;
            std::ofstream logFile;
            std::deque<SyncContext> syncQueue;
            TagReaderList tagReaders;
            IndexerSourceList sources;
            std::shared_ptr<musik::core::Settings> prefs;
            std::optional<db::ScopedTransaction> trackTransaction;
            std::vector<std::filesystem::path> newThumbnails;
            std::chrono::steady_clock::time_point lastBatchCommit;
            bool refreshMetadata { false };
            std::vector<std::string> paths;
            std::shared_ptr<musik::core::plugin::IndexerSource> currentSource;
            std::shared_ptr<musik::core::audio::Stream> analysisStream;
    };

    typedef std::shared_ptr<Indexer> IndexerPtr;

} }
