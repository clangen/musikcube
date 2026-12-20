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

#include "Transcoder.h"
#include "musikcore/common/Filesystem.h"
#include "BlockingTranscoder.h"
#include "TranscodingAudioDataStream.h"
#include "Constants.h"
#include "Util.h"
#include <musikcore/plugin/encoder.h>

#include <thread>
#include <set>
#include <atomic>
#include <condition_variable>
#include <map>
#include <filesystem>
#include <functional>
#include <chrono>

using musik::core::sdk::fs::pathToUtf8;

namespace fs = std::filesystem;

using namespace std::chrono;
using server::EncoderOwner;

static std::mutex transcoderMutex;
static std::condition_variable waitForTranscode;
static std::set<std::string> runningBlockingTranscoders;

static EncoderOwner getEncoder(Context& context, const std::string& format) {
    const auto extension = "." + format;
    auto encoder = std::make_unique<mc_encoder>(mc_encoder MC_ENCODER_DEFAULT);
    const auto& media = *context.media;
    if (media.create_encoder(media.context, extension.c_str(), encoder.get(), nullptr) != MC_OK) {
        return {};
    }
    return EncoderOwner(encoder.release());
}

static std::string cachePath(Context& context) {
    fs::path fsPath = musik::core::sdk::fs::pathFromUtf8(context.dataDirectory) / "cache" / "transcoder";
    if (!fs::exists(fsPath)) {
        fs::create_directories(fsPath);
    }
    return pathToUtf8(fsPath);
}

static void iterateTranscodeCache(Context& context, std::function<void(fs::path)> cb) {
    if (cb) {
        fs::directory_iterator end;
        fs::directory_iterator file(musik::core::sdk::fs::pathFromUtf8(cachePath(context)));
        while (file != end) {
            if (!is_directory(file->status())) {
                cb(file->path());
            }
            ++file;
        }
    }
}

void Transcoder::RemoveTempTranscodeFiles(Context& context) {
    iterateTranscodeCache(context, [](fs::path p) {
        if (pathToUtf8(p.extension()) == ".tmp") {
            std::error_code ec;
            fs::remove(p, ec);
        }
    });
}

void Transcoder::PruneTranscodeCache(Context& context) {
    std::multimap<fs::file_time_type, fs::path> sorted;

    iterateTranscodeCache(context, [&sorted](fs::path p) {
        if (p.extension() != ".tmp") {
            std::error_code error;
            const auto written = fs::last_write_time(p, error);
            if (!error) {
                sorted.emplace(written, p);
            }
        }
    });

    int maxSize = context.settings.Integer(
        serverprefs::CacheCount.c_str(),
        serverprefs::DefaultCacheCount);

    int extra = (int) sorted.size() - (maxSize - 1);
    auto it = sorted.begin();
    while (extra > 0 && it != sorted.end()) {
        auto p = it->second;
        std::error_code ec;
        if (fs::remove(p, ec)) {
            --extra;
        }
        ++it;
    }
}

static void getTempAndFinalFilename(
    Context& context,
    const std::string& uri,
    size_t bitrate,
    const std::string& format,
    std::string& tempFn,
    std::string& finalFn)
{
    const auto leaf = std::to_string(std::hash<std::string>()(uri)) + "-" + std::to_string(bitrate) + "." + format;
    finalFn = pathToUtf8(musik::core::sdk::fs::pathFromUtf8(cachePath(context)) / musik::core::sdk::fs::pathFromUtf8(leaf));

    static std::atomic<uint64_t> sequence { 0 };
    do {
        tempFn = finalFn + "." + std::to_string(sequence.fetch_add(1)) + ".tmp";
    } while (fs::exists(musik::core::sdk::fs::pathFromUtf8(tempFn)));
}

mc_result Transcoder::Transcode(Context& context, const std::string& uri, size_t bitrate,
    const std::string& format, Request request, std::unique_ptr<server::ResponseBody>& response)
{
    if (format.empty() || format.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") !=
        std::string::npos)
    {
        return MC_ERROR_UNSUPPORTED;
    }

    EncoderOwner encoder(getEncoder(context, format));
    if (!encoder) {
        return MC_ERROR_UNSUPPORTED;
    }
    std::string temp, destination;
    getTempAndFinalFilename(context, uri, bitrate, format, temp, destination);
    const auto path = musik::core::sdk::fs::pathFromUtf8(destination);
    if (fs::exists(path)) {
        if (auto cached = server::OpenFileBody(*context.media, destination)) {
            std::error_code error;
            fs::last_write_time(path, fs::file_time_type::clock::now(), error);
            response = std::move(cached);
            return MC_OK;
        }
    }

    if (encoder->api->streaming) {
        const bool synchronous = context.settings.Boolean(serverprefs::SynchronousTranscoding.c_str(),
            defaults::transcoder_synchronous);
        const bool wait = synchronous || request == Request::CompleteFile || (request == Request::PartialTrack &&
            context.settings.Boolean(prefs::transcoder_synchronous_fallback.c_str(),
                defaults::transcoder_synchronous_fallback));
        const bool cache = context.settings.Integer(serverprefs::CacheCount.c_str(),
            serverprefs::DefaultCacheCount) > 0;
        if (cache) {
            PruneTranscodeCache(context);
        }

        auto body = std::make_unique<TranscodingAudioDataStream>(std::move(encoder), bitrate);
        const auto status = body->Open(
            context, uri, synchronous, (cache || wait) ? temp : "", cache ? destination : "");
        if (status != MC_OK) {
            return status;
        }
        /* an unknown-duration source might never finish. let asynchronous
        clients read it live even when they normally need an exact length. */
        if (!wait || !body->IsCaching()) {
            response = std::move(body);
            return MC_OK;
        }

        /* wait-mode must serve the completed encoded file, even when the
        selected codec can stream. a failed encode never publishes a cache. */
        response = body->Finish(context);
        return response ? MC_OK : MC_ERROR_IO;
    }

    {
        /* requests for the same encoding share one completed file. other
        formats or bitrates of the same source can progress independently. */
        std::unique_lock lock(transcoderMutex);
        if (!runningBlockingTranscoders.insert(destination).second) {
            waitForTranscode.wait(lock, [&] { return !runningBlockingTranscoders.count(destination); });
            lock.unlock();
            response = server::OpenFileBody(*context.media, destination);
            return response ? MC_OK : MC_ERROR_IO;
        }
    }
    struct Completion {
        const std::string& destination;
        ~Completion() {
            std::lock_guard lock(transcoderMutex);
            runningBlockingTranscoders.erase(destination);
            waitForTranscode.notify_all();
        }
    } completion {
        .destination = destination,
    };
    PruneTranscodeCache(context);
    const auto status = BlockingTranscoder::Run(context, *encoder, uri, temp, destination, bitrate);
    if (status != MC_OK) {
        return status;
    }
    response = server::OpenFileBody(*context.media, destination);
    return response ? MC_OK : MC_ERROR_IO;
}

int Transcoder::GetActiveCount() {
    return BlockingTranscoder::GetActiveCount() + TranscodingAudioDataStream::GetActiveCount();
}
