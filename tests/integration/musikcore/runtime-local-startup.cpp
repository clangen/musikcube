/* a saved server must remain offline until a remote session connects. */
#include <musikcore/musikcore.hpp>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include "../../support/check.h"

#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {
    using namespace musik::core;
    using namespace std::chrono_literals;

    /* keep accepted sockets open without answering the websocket handshake so
    an attempted connection cannot disappear before the owner observes it. */
    class ConnectionProbe {
        public:
            /* listen before context creation, so an eager connection cannot be missed. */
            ConnectionProbe()
            : acceptor(io, { asio::ip::address_v4::loopback(), 0 }) {
                this->Accept();
                this->worker = std::thread([this] {
                    this->io.run();
                });
            }

            /* retire callbacks before their captured owner and socket storage disappear. */
            ~ConnectionProbe() {
                this->io.stop();
                this->worker.join();
            }

            /* use an ephemeral port, independent of user servers or fixed fixtures. */
            unsigned short Port() const {
                return this->acceptor.local_endpoint().port();
            }

            size_t Accepted() {
                std::lock_guard lock(this->mutex);
                return this->accepted;
            }

            bool WaitFor(size_t expected) {
                std::unique_lock lock(this->mutex);
                return this->changed.wait_for(lock, 5s, [&] {
                    return this->accepted >= expected;
                });
            }

        private:
            /* rearm on the listener thread; destruction stops and joins it before
            the acceptor, sockets, or callback's captured owner can be destroyed. */
            void Accept() {
                auto socket = std::make_shared<asio::ip::tcp::socket>(this->io);
                this->acceptor.async_accept(*socket, [this, socket](const asio::error_code& error) {
                    if (!error) {
                        this->sockets.push_back(std::move(*socket));
                        {
                            std::lock_guard lock(this->mutex);
                            ++this->accepted;
                            this->changed.notify_all();
                        }
                        this->Accept();
                    }
                });
            }

            asio::io_context io;
            asio::ip::tcp::acceptor acceptor;
            std::vector<asio::ip::tcp::socket> sockets;
            std::mutex mutex;
            std::condition_variable changed;
            size_t accepted = 0;
            std::thread worker;
    };

    bool checkTrackUris() {
        using Remote = library::RemoteLibraryService;
        Remote::ConnectionOptions endpoint {
            .host = "127.0.0.1",
            .httpTls = true,
        };
        Remote remote("Test", nullptr, LibraryService::Scope::Shared, [&] {
            return endpoint;
        });
        const auto allowsUntrusted = [&](bool expected) {
            const auto flag = expected ? "\"allowUntrustedCertificate\":true" : "\"allowUntrustedCertificate\":false";
            return remote.GetTrackUri(42, "track.mp3").find(flag) != std::string::npos;
        };
        if (!TEST_CHECK(allowsUntrusted(false))) {
            return false;
        }
        endpoint.httpTlsAllowUntrustedCertificate = true;
        if (!TEST_CHECK(allowsUntrusted(true))) {
            return false;
        }
        endpoint.httpTls = false;
        if (!TEST_CHECK(allowsUntrusted(false))) {
            return false;
        }

        /* long provider URIs must survive remote-track wrapping intact. */
        const std::string longUri = std::string(5000, 'a') + "-tail.mp3";
        return TEST_CHECK(remote.GetTrackUri(43, longUri).find(longUri) != std::string::npos);
    }
}

int main() {
    if (!checkTrackUris()) {
        return 1;
    }
    ConnectionProbe probe;
    const auto settings = Settings::ForComponent(prefs::components::Settings);
    settings->SetString(prefs::keys::RemoteLibraryHostname, "127.0.0.1");
    settings->SetInt(prefs::keys::RemoteLibraryWssPort, probe.Port());
    settings->SetBool(prefs::keys::RemoteLibraryWssTls, false);
    settings->SetBool(prefs::keys::RemoteLibraryViewed, true);
    settings->SetInt(prefs::keys::LibraryType, static_cast<int>(LibraryService::Type::Remote));

    auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_LIBRARY;
    {
        /* local creation and repeated local selection must leave the saved
        endpoint untouched, even when the persisted preferred library is remote. */
        api::Context context(options);
        context.SetLibrary(context.GetDefaultLocalLibrary());
        if (!TEST_CHECK(context.Dispatch() == MC_OK) ||
            !TEST_CHECK(context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL) ||
            !TEST_CHECK(probe.Accepted() == 0))
        {
            return 1;
        }

        auto endpoint = mc_remote_session_options MC_REMOTE_SESSION_OPTIONS_DEFAULT;
        endpoint.host = "127.0.0.1";
        endpoint.websocket_port = probe.Port();
        api::RemoteSession session(endpoint);
        session.Connect(context, [](mc_result, mc_remote_state, std::string_view) {});
        if (!TEST_CHECK(probe.WaitFor(1)) ||
            !TEST_CHECK(context.GetLibraryStatus().kind == MC_LIBRARY_LOCAL) ||
            !TEST_CHECK(session.Disconnect() == MC_OK) || !TEST_CHECK(context.Close() == MC_OK))
        {
            return 1;
        }
    }
    return TEST_CHECK(probe.Accepted() == 1) ? 0 : 1;
}
