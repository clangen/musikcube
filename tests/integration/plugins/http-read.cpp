#include "../../support/PluginTestDispatcher.h"
#include <musikcore/common/Filesystem.h>
#include "../../support/plugins/PluginCandidates.h"
#include <musikcore/api-impl/plugin/PluginRegistry.h>
#include <musikcore/plugin/settings.h>

#include <asio/ip/tcp.hpp>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <set>
#include <condition_variable>

using namespace std::chrono_literals;

namespace {
    constexpr size_t Chunk = 32768;
    constexpr std::string_view HttpId = "b153adad-ee98-4331-ad32-4ff7f34828cd";

    /* fail immediately so a missing publication cannot leave either test thread waiting. */
    void require(bool condition, const char* message) {
        if (!condition) {
            std::fprintf(stderr, "progressive HTTP read: %s\n", message);
            std::abort();
        }
    }

    /* hold back each response segment until requested. the consumer must receive
    the first two before we close the HTTP connection and release the short tail. */
    void serve(asio::ip::tcp::acceptor& acceptor, std::future<void> append, std::future<void> finish) {
        asio::ip::tcp::iostream socket;
        acceptor.accept(socket.rdbuf()->socket());
        std::string line;
        while (std::getline(socket, line) && line != "\r") {
        }
        socket << "HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n\r\n"
               << std::string(Chunk, 'A') << std::flush;
        require(append.wait_for(5s) == std::future_status::ready, "first chunk consumed before EOF");
        socket << std::string(Chunk, 'B') << std::flush;
        require(finish.wait_for(5s) == std::future_status::ready, "second chunk consumed before EOF");
        socket << 'C' << std::flush;
    }
}

/* each client loads the shipped provider and creates a stream before any disk
work. separate client processes can share the same application data directory. */
template<typename Work>
static void withHttpStream(const std::string& directory, const std::string& data, Work work,
    musik::core::ffi::PluginLogger logger = {}) {
    using musik::core::ffi::PluginRegistry;
    PluginRegistry registry(pluginTestDispatcher(), std::move(logger));
    require(registry.Initialize(directory) == MC_OK, "load registry");
    const auto factory = registry.Find<mc_stream_factory>(HttpId);
    require(static_cast<bool>(factory), "find HTTP source");

    mc_plugin_settings_service settings = MC_PLUGIN_SETTINGS_SERVICE_DEFAULT;
    settings.read_integer = [](void*, const mc_integer_setting* field, int32_t* value) -> mc_result {
        const std::string_view key(field->key);
        *value = key == "precache_buffer_size_bytes" || key == "chunk_size_bytes" ? Chunk : field->default_value;
        return MC_OK;
    };
    mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
    services.data_directory = data.c_str();
    services.settings = &settings;
    mc_stream stream = MC_STREAM_DEFAULT;
    require(factory.Invoke([&](const auto& table) {
        stream.api = table.instance_api;
        return table.create(table.context, &services, &stream.instance, nullptr);
    }) == MC_OK, "create stream");
    work(stream);
    stream.api->destroy(stream.instance);
    require(registry.Shutdown() == MC_OK, "release registry");
}

int checkHttpCacheClient(const char* plugins, const char* directory, const std::string& url, char expected) {
    withHttpStream(plugins, directory, [&](const mc_stream& stream) {
        require(stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open shared-cache stream");
        std::array<char, Chunk> buffer;
        size_t total = 0;
        mc_read_state state = MC_READ_MORE;
        while (state != MC_READ_END) {
            size_t bytes = 0;
            require(stream.api->read(stream.instance, buffer.data(), buffer.size(), &bytes, &state, nullptr) == MC_OK,
                "read shared-cache stream");
            require(std::string_view(buffer.data(), bytes) == std::string(bytes, expected), "received another track");
            if (!total && bytes) {
                std::puts("ready");
                std::fflush(stdout);
            }
            total += bytes;
        }
        require(total == Chunk + 1, "complete cached track length");
    });
    return 0;
}

int checkProgressiveHttpRead(const char* pluginPath) {
    /* a sibling of the plugins directory preserves standalone ../lib lookup. */
    const auto dll = musik::core::sdk::fs::pathFromUtf8(pluginPath);
    PluginCandidates files(dll.parent_path().parent_path());
    files.Add(dll, "httpdatastream");
    const auto data = files.Directory("data");
    std::mutex waitMutex;
    std::condition_variable changed;
    std::set<std::string> waits;
    const auto observe = [&](mc_log_level level, mc_string_view, mc_string_view text) {
        if (level == MC_LOG_VERBOSE) {
            std::lock_guard lock(waitMutex);
            waits.emplace(text.data, text.length);
            changed.notify_all();
        }
    };
    const auto awaitWait = [&](const char* reason) {
        std::unique_lock lock(waitMutex);
        require(changed.wait_for(lock, 5s, [&] { return waits.erase(reason) != 0; }), reason);
    };
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        require(!fs::exists(musik::core::sdk::fs::pathFromUtf8(data)), "creating an unopened stream touched the filesystem");
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/progressive";
        std::promise<void> append, finish;
        std::thread writer(serve, std::ref(listener), append.get_future(), finish.get_future());

        require(stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open on the flushed prefix");

        std::array<char, Chunk + 1> buffer;
        size_t bytes = 0;
        mc_read_state state = MC_READ_MORE;
        const auto read = [&] {
            return stream.api->read(stream.instance, buffer.data(), buffer.size(), &bytes, &state, nullptr);
        };
        require(read() == MC_OK && bytes == Chunk && state == MC_READ_MORE &&
            std::string_view(buffer.data(), bytes) == std::string(Chunk, 'A'), "read a short published prefix");

        mc_stream_info info = MC_STREAM_INFO_DEFAULT;
        require(stream.api->get_info(stream.instance, &info) == MC_OK &&
            !(info.flags & MC_STREAM_LENGTH_KNOWN), "open-ended response has unknown length");
        require(stream.api->seek(stream.instance, Chunk + 1, nullptr) == MC_ERROR_UNSUPPORTED,
            "unknown-length stream cannot seek beyond published bytes");
        require(stream.api->struct_size >= sizeof(mc_stream_vtable) && stream.api->set_seek_pending,
            "HTTP provides seek wakeups");
        auto blocked = std::async(std::launch::async, read);
        awaitWait("read waiting for HTTP data");
        stream.api->set_seek_pending(stream.instance, 1);
        require(blocked.get() == MC_ERROR_BUSY && !bytes, "seek wakes a blocked read");
        require(read() == MC_ERROR_BUSY && !bytes &&
            stream.api->seek(stream.instance, 0, nullptr) == MC_ERROR_BUSY,
            "a pending seek also prevents new reads and seeks from blocking");
        stream.api->set_seek_pending(stream.instance, 0);
        require(stream.api->seek(stream.instance, 0, nullptr) == MC_OK &&
            read() == MC_OK && bytes == Chunk &&
            std::string_view(buffer.data(), bytes) == std::string(Chunk, 'A'),
            "seek and reread published bytes while download is active");

        /* launch the read before releasing the server. a premature zero-byte
        result fails here; a reader waiting for EOF misses the next deadline. */
        auto next = std::async(std::launch::async, [&] {
            return read();
        });
        awaitWait("read waiting for HTTP data");
        append.set_value();
        require(next.wait_for(5s) == std::future_status::ready && next.get() == MC_OK && bytes == Chunk &&
            state == MC_READ_MORE && std::string_view(buffer.data(), bytes) == std::string(Chunk, 'B'),
            "another published chunk wakes the read before EOF");

        finish.set_value();
        require(read() == MC_OK && bytes == 1 && buffer[0] == 'C' && state == MC_READ_END, "publish the short final tail");
        require(read() == MC_OK && !bytes && state == MC_READ_END, "EOF after the final byte");
        writer.join();
    }, observe);

    /* an interrupted stream must wake readers and seekers waiting for bytes
    the server has not yet sent. the server gate makes the stall reproducible. */
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/stalled";
        std::promise<void> release;
        auto released = release.get_future();
        std::thread server([&] {
            Tcp::iostream socket;
            listener.accept(socket.rdbuf()->socket());
            std::string line;
            while (std::getline(socket, line) && line != "\r") {}
            socket << "HTTP/1.0 200 OK\r\nContent-Length: 65536\r\nContent-Type: audio/test\r\n\r\n"
                   << std::string(Chunk, 'A') << std::flush;
            require(released.wait_for(5s) == std::future_status::ready, "release stalled server");
        });

        require(stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open published prefix before stall");
        mc_stream_info info = MC_STREAM_INFO_DEFAULT;
        const auto infoStatus = stream.api->get_info(stream.instance, &info);
        require(infoStatus == MC_OK &&
            (info.flags & MC_STREAM_LENGTH_KNOWN) && info.length_bytes == 2 * Chunk &&
            std::string_view(info.content_type.data, info.content_type.length) == "audio/test",
            "publish response length and content type");
        std::array<char, Chunk> buffer;
        size_t bytes = 0;
        mc_read_state state = MC_READ_MORE;
        require(stream.api->read(stream.instance, buffer.data(), buffer.size(), &bytes, &state, nullptr) == MC_OK &&
            bytes == Chunk, "consume published prefix");
        auto blocked = std::async(std::launch::async, [&] {
            return stream.api->seek(stream.instance, Chunk + 1, nullptr);
        });
        awaitWait("seek waiting for HTTP data");
        stream.api->set_seek_pending(stream.instance, 1);
        require(blocked.get() == MC_ERROR_BUSY, "new seek wakes a blocked seek");
        stream.api->set_seek_pending(stream.instance, 0);
        uint64_t offset = 0;
        require(stream.api->tell(stream.instance, &offset) == MC_OK && offset == Chunk,
            "superseded seek preserves the cursor");

        auto reader = std::async(std::launch::async, [&] {
            size_t count = 0;
            mc_read_state readState = MC_READ_MORE;
            return stream.api->read(stream.instance, buffer.data(), buffer.size(), &count, &readState, nullptr);
        });
        auto seeker = std::async(std::launch::async, [&] {
            return stream.api->seek(stream.instance, Chunk + 1, nullptr);
        });
        awaitWait("read waiting for HTTP data");
        awaitWait("seek waiting for HTTP data");
        stream.api->interrupt(stream.instance);
        require(reader.wait_for(2s) == std::future_status::ready && reader.get() == MC_ERROR_CANCELLED,
            "interrupt wakes blocked read");
        require(seeker.wait_for(2s) == std::future_status::ready && seeker.get() == MC_ERROR_CANCELLED,
            "interrupt wakes blocked seek");
        stream.api->set_seek_pending(stream.instance, 0);
        require(stream.api->seek(stream.instance, 0, nullptr) == MC_ERROR_CANCELLED,
            "clearing a seek cannot undo cancellation");
        release.set_value();
        server.join();
    }, observe);

    /* redirects must publish metadata from the final response, not the
    intermediate response, and leave the complete body readable. */
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto base = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        const auto url = base + "/redirect";
        std::thread server([&] {
            for (int index = 0; index < 2; ++index) {
                Tcp::iostream socket;
                listener.accept(socket.rdbuf()->socket());
                std::string line;
                while (std::getline(socket, line) && line != "\r") {}
                if (index == 0) {
                    socket << "HTTP/1.0 302 Found\r\nLocation: " << base
                           << "/final\r\nContent-Type: audio/wrong\r\nContent-Length: 0\r\n\r\n" << std::flush;
                }
                else {
                    socket << "HTTP/1.0 200 OK\r\nContent-Type: audio/final\r\nContent-Length: "
                           << Chunk << "\r\n\r\n" << std::string(Chunk, 'R') << std::flush;
                }
            }
        });
        require(stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open redirected response");
        mc_stream_info info = MC_STREAM_INFO_DEFAULT;
        require(stream.api->get_info(stream.instance, &info) == MC_OK &&
            (info.flags & MC_STREAM_LENGTH_KNOWN) && info.length_bytes == Chunk &&
            std::string_view(info.content_type.data, info.content_type.length) == "audio/final",
            "publish final response metadata after redirect");
        std::array<char, Chunk> buffer;
        size_t bytes = 0;
        mc_read_state state = MC_READ_MORE;
        require(stream.api->read(stream.instance, buffer.data(), buffer.size(), &bytes, &state, nullptr) == MC_OK &&
            bytes == Chunk && std::string_view(buffer.data(), bytes) == std::string(Chunk, 'R'),
            "read redirected response body");
        server.join();
    });

    /* remote-track selectors carry credentials and media identity separately
    from the URL used for the network transfer. */
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/private";
        const auto selector = "musikcore://remote-track/{\"uri\":\"" + url +
            "\",\"originalUri\":\"original.flac\",\"type\":\".flac\",\"password\":\"password\"}";
        bool authorized = false;
        std::thread server([&] {
            Tcp::iostream socket;
            listener.accept(socket.rdbuf()->socket());
            std::string line;
            while (std::getline(socket, line) && line != "\r") {
                if (line == "Authorization: Basic ZGVmYXVsdDpwYXNzd29yZA==\r") {
                    authorized = true;
                }
            }
            socket << "HTTP/1.0 200 OK\r\nContent-Length: " << Chunk << "\r\n\r\n"
                   << std::string(Chunk, 'P') << std::flush;
        });
        require(stream.api->open(stream.instance, selector.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "open authenticated remote track");
        server.join();
        require(authorized, "remote track supplies basic credentials");
        mc_stream_info info = MC_STREAM_INFO_DEFAULT;
        require(stream.api->get_info(stream.instance, &info) == MC_OK &&
            std::string_view(info.uri.data, info.uri.length) == "original.flac" &&
            std::string_view(info.extension.data, info.extension.length) == "flac",
            "remote track preserves original identity and media type");
    });

    waits.clear();
    /* opening waits for the first published chunk. cancellation must return
    even when a server sends headers but never sends the body. */
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/open-stall";
        std::promise<void> accepted, release;
        auto released = release.get_future();
        std::thread server([&] {
            Tcp::iostream socket;
            listener.accept(socket.rdbuf()->socket());
            std::string line;
            while (std::getline(socket, line) && line != "\r") {}
            socket << "HTTP/1.0 200 OK\r\nContent-Length: 65536\r\n\r\n" << std::flush;
            accepted.set_value();
            require(released.wait_for(5s) == std::future_status::ready, "release stalled open server");
        });
        auto opening = std::async(std::launch::async, [&] {
            return stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr);
        });
        require(accepted.get_future().wait_for(2s) == std::future_status::ready, "server received open request");
        awaitWait("waiting for initial HTTP data");
        stream.api->interrupt(stream.instance);
        require(opening.wait_for(2s) == std::future_status::ready && opening.get() == MC_ERROR_CANCELLED,
            "interrupt wakes blocked open");
        release.set_value();
        server.join();
    }, observe);

    /* the next track can stay busy for more than the ordinary ten
    rate-limit retries. no audio or stale length may leak from a refusal. */
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/busy";
        std::thread server([&] {
            constexpr int refusals = 11;
            for (int attempt = 0; attempt <= refusals; ++attempt) {
                Tcp::iostream socket;
                listener.accept(socket.rdbuf()->socket());
                std::string line;
                while (std::getline(socket, line) && line != "\r") {
                }
                if (attempt < refusals) {
                    socket << "HTTP/1.0 429 Too Many Requests\r\nrEtRy-AfTeR: 1\r\nContent-Length: 0\r\n\r\n";
                }
                else {
                    socket << "HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\nabc";
                }
                socket.flush();
            }
        });
        require(stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr) == MC_OK,
            "retry until the stream is available");
        server.join();
        char buffer[4];
        size_t bytes = 0;
        mc_read_state state = MC_READ_MORE;
        require(stream.api->read(stream.instance, buffer, sizeof(buffer), &bytes, &state, nullptr) == MC_OK &&
                state == MC_READ_END && std::string_view(buffer, bytes) == "abc",
            "read only the successful response");
    });

    /* a server-directed wait is cancellable. a delay beyond the entire
    budget must fail without sending another request. */
    for (const auto seconds : { 600, 601 }) {
        withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
            asio::io_context sockets;
            using Tcp = asio::ip::tcp;
            Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
            const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/delay";
            auto opening = std::async(std::launch::async, [&] {
                return stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr);
            });
            {
                Tcp::iostream socket;
                listener.accept(socket.rdbuf()->socket());
                std::string line;
                while (std::getline(socket, line) && line != "\r") {
                }
                socket << "HTTP/1.0 429 Too Many Requests\r\nRetry-After: " << seconds
                       << "\r\nContent-Length: 0\r\n\r\n" << std::flush;
            }
            if (seconds == 600) {
                awaitWait("waiting to retry HTTP transfer");
                stream.api->interrupt(stream.instance);
                require(opening.get() == MC_ERROR_CANCELLED, "interrupt cancels a requested retry");
            }
            else {
                require(opening.get() == MC_ERROR_IO, "reject excessive retry delays");
            }
        }, observe);
    }

    std::string diagnostic;
    std::mutex diagnosticMutex;
    auto logger = [&](mc_log_level level, mc_string_view, mc_string_view message) {
        if (level == MC_LOG_ERROR) {
            std::lock_guard lock(diagnosticMutex);
            diagnostic.assign(message.data, message.length);
        }
    };
    withHttpStream(files.Directory(), data, [&](const mc_stream& stream) {
        asio::io_context sockets;
        using Tcp = asio::ip::tcp;
        Tcp::acceptor listener(sockets, { asio::ip::address_v4::loopback(), 0 });
        const auto url = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/secret-token";
        std::thread server([&] {
            Tcp::iostream socket;
            listener.accept(socket.rdbuf()->socket());
            std::string line;
            while (std::getline(socket, line) && line != "\r") {}
            socket << "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n" << std::flush;
        });
        const auto status = stream.api->open(stream.instance, url.c_str(), MC_STREAM_OPEN_READ, nullptr);
        server.join();
        require(status == MC_ERROR_IO, "HTTP failure reaches caller");
        std::lock_guard lock(diagnosticMutex);
        require(diagnostic.find("404") != std::string::npos, "HTTP failure is logged with status");
        require(diagnostic.find("secret-token") == std::string::npos, "HTTP diagnostic excludes URL secrets");
    }, logger);
    return 0;
}
