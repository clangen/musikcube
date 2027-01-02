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

#include <pch.hpp>
#include <musikcore/log.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/common/primitives.h>
#include <musikcore/debug.h>
#include <musikcore/support/Common.h>
#include <functional>
#include <string>
#include <string_view>
#include <musikcore/runtime/Dispatcher.h>
#include <atomic>
#include <mutex>
#include <cstdlib>
#include <memory>
#include <iostream>
#include <time.h>

using namespace musik::core;

namespace {
    using Backend = musik::debug::IBackend;
    enum class debug_level { verbose, info, warning, error };

    struct LogEntry : runtime::Message {
        LogEntry(runtime::IMessageTarget* target, debug_level level, std::string tag, std::string text)
            : Message(target, static_cast<int>(level), 0, 0), tag(std::move(tag)), text(std::move(text)) {}
        std::string tag;
        std::string text;
    };

    class Logger final : public runtime::IMessageTarget {
    public:
        explicit Logger(std::vector<std::unique_ptr<Backend>> backends) : backends(std::move(backends)) {
            loggerDispatcher.Queue()->Register(this);
            loggerDispatcher.StartWorker();
        }

        void Write(debug_level level, const std::string& tag, std::string text) {
            loggerDispatcher.Queue()->Post(std::make_shared<LogEntry>(this, level, tag, std::move(text)));
        }

        void Stop() { loggerDispatcher.Shutdown(); }

    private:
        void ProcessMessage(runtime::IMessage& message) override {
            const auto& entry = static_cast<LogEntry&>(message);
            for (const auto& backend : backends) {
                switch (static_cast<debug_level>(message.Type())) {
                    case debug_level::verbose: backend->verbose(entry.tag, entry.text); break;
                    case debug_level::info: backend->info(entry.tag, entry.text); break;
                    case debug_level::warning: backend->warning(entry.tag, entry.text); break;
                    case debug_level::error: backend->error(entry.tag, entry.text); break;
                }
            }
        }

        std::vector<std::unique_ptr<Backend>> backends;
        runtime::Dispatcher loggerDispatcher{"logger"};
    };

    // Older libc++ versions only support atomic operations on shared_ptr directly.
#ifdef __cpp_lib_atomic_shared_ptr
    std::atomic<std::shared_ptr<Logger>> logger;
#else
    std::shared_ptr<Logger> logger;
#endif
    std::mutex lifecycle;
}

void musik::debug::Start(std::vector<musik::debug::IBackend*> backends) {
    std::vector<std::unique_ptr<IBackend>> owned;
    owned.reserve(backends.size());
    for (auto* backend : backends) {
        owned.emplace_back(backend);
    }
    TryStart(std::move(owned));
}

bool musik::debug::TryStart(std::vector<std::unique_ptr<IBackend>> backends) {
    std::lock_guard lock(lifecycle);
    if (std::atomic_load(&logger)) return false;

    /* ncurses can call exit() during initialization. Join the logger before
       static destruction releases its backends. */
    static const bool registered = std::atexit(&musik::debug::Shutdown) == 0;
    (void)registered;
    std::atomic_store(&logger, std::make_shared<Logger>(std::move(backends)));
    info("LOG SESSION", "---------- START ----------");
    return true;
}

void musik::debug::Shutdown() {
    std::lock_guard lock(lifecycle);
    if (auto current = std::atomic_exchange(&logger, std::shared_ptr<Logger>{})) current->Stop();
}

static void enqueue(debug_level level, const std::string& tag, const std::string& string) noexcept {
    static constexpr std::string_view remoteTrackPrefix = "musikcore://remote-track/";
    const auto remoteTrack = string.find(remoteTrackPrefix);

    try {
        if (auto current = std::atomic_load(&logger)) {
            /* A remote track URI embeds its server credentials in the payload. */
            auto text = remoteTrack == std::string::npos
                ? string
                : string.substr(0, remoteTrack + remoteTrackPrefix.size()) + "[redacted]";
            current->Write(level, tag, std::move(text));
        }
    }
    catch (...) {
        fprintf(stderr, "[%d] [%s] %s", static_cast<int>(level), tag.c_str(),
            remoteTrack == std::string::npos ? string.c_str() : "[redacted remote track URI]");
    }
}

void musik::debug::verbose(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::verbose, tag, string);
}

void musik::debug::v(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::verbose, tag, string);
}

void musik::debug::info(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::info, tag, string);
}

void musik::debug::i(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::info, tag, string);
}

void musik::debug::warning(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::warning, tag, string);
}

void musik::debug::w(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::warning, tag, string);
}

void musik::debug::error(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::error, tag, string);
}

void musik::debug::e(const std::string& tag, const std::string& string) noexcept {
    enqueue(debug_level::error, tag, string);
}

////////// backend utils //////////

namespace musik {

    static std::string timestamp() {
        time_t rawtime = { 0 };
        struct tm * timeinfo;
        char buffer [64];
        time(&rawtime);
        timeinfo = localtime (&rawtime);
        strftime (buffer, sizeof(buffer), "%T", timeinfo);
        return std::string(buffer);
    }

    static void writeTo(
        std::ostream& out,
        const std::string& level,
        const std::string& tag,
        const std::string& message)
    {
        out << timestamp() << " [" << level << "] [" << tag << "] " << message << "\n";
        out.flush();
    }

}

////////// FileBackend //////////

namespace musik {

    debug::FileBackend::FileBackend(const std::string& fn)
    : out(fn.c_str()) {

    }

    debug::FileBackend::FileBackend(FileBackend&& fn) {
        this->out.swap(fn.out);
    }

    debug::FileBackend::~FileBackend() {
    }

    void debug::FileBackend::verbose(const std::string& tag, const std::string& string) {
        writeTo(this->out, "verbose", tag, string);
    }

    void debug::FileBackend::info(const std::string& tag, const std::string& string) {
        writeTo(this->out, "info", tag, string);
    }

    void debug::FileBackend::warning(const std::string& tag, const std::string& string) {
        writeTo(this->out, "warning", tag, string);
    }

    void debug::FileBackend::error(const std::string& tag, const std::string& string) {
        writeTo(this->out, "error", tag, string);
    }

}

////////// SimpleFileBackend //////////

namespace musik {

    debug::SimpleFileBackend::SimpleFileBackend()
    : FileBackend(GetDataDirectory() + "log.txt") {
    }

}

////////// ConsoleBackend //////////

namespace musik {

    debug::ConsoleBackend::ConsoleBackend() {
    }

    debug::ConsoleBackend::~ConsoleBackend() {
    }

    void debug::ConsoleBackend::verbose(const std::string& tag, const std::string& string) {
        writeTo(std::cout, "verbose", tag, string);
    }

    void debug::ConsoleBackend::info(const std::string& tag, const std::string& string) {
        writeTo(std::cout, "info", tag, string);
    }

    void debug::ConsoleBackend::warning(const std::string& tag, const std::string& string) {
        writeTo(std::cout, "warning", tag, string);
    }

    void debug::ConsoleBackend::error(const std::string& tag, const std::string& string) {
        writeTo(std::cerr, "error", tag, string);
    }

}

mc_result MC_CALL mc_log_write(mc_log_level level, const char* tag, const char* text) {
    using namespace musik::core::ffi;
    if (level > MC_LOG_ERROR || !valid_text(tag) || !valid_text(text)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&] {
        enqueue(static_cast<debug_level>(level), std::string(tag ? tag : ""),
            std::string(text ? text : ""));
        return MC_OK;
    });
}
