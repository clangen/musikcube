/* connects the CLI to a daemon on a private Unix socket. each connection carries one
newline-terminated command name and one reply: a success or failure marker followed by printable text. */
#include "ipc.h"

#include <ev++.h>
#include <map>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
    struct Socket {
        int fd;
        ~Socket() {
            if (fd >= 0) {
                close(fd);
            }
        }
    };

    std::string socketPath(pid_t pid, bool create) {
        /* the lockfile can have an arbitrarily long path. keep the socket name short
        enough for sockaddr_un and prevent other users from connecting or replacing it. */
        const auto directory = "/tmp/musikcubed-" + std::to_string(geteuid());
        if (create && mkdir(directory.c_str(), 0700) < 0 && errno != EEXIST) {
            throw std::system_error(errno, std::generic_category(), "create daemon socket directory");
        }
        struct stat info {};
        if (lstat(directory.c_str(), &info) < 0 || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() ||
            (info.st_mode & 0777) != 0700)
        {
            throw std::runtime_error("expected a private daemon socket directory at " + directory);
        }
        return directory + "/" + std::to_string(pid) + ".sock";
    }

    sockaddr_un address(const std::string& path) {
        sockaddr_un addr {};
        addr.sun_family = AF_UNIX;
        if (path.size() >= sizeof(addr.sun_path)) {
            throw std::runtime_error("daemon socket path too long");
        }
        std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
        return addr;
    }

    bool configure(int fd, bool nonblocking) {
        return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && (!nonblocking || fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
    }

    int openSocket(bool nonblocking) {
        Socket socket { ::socket(AF_UNIX, SOCK_STREAM, 0) };
        if (socket.fd < 0 || !configure(socket.fd, nonblocking)) {
            throw std::system_error(errno, std::generic_category(), "open daemon socket");
        }
        return std::exchange(socket.fd, -1);
    }
}

namespace ipc {
    struct Listener::State {
        ev::loop_ref loop;
        Handler onRequest;
        const std::string path;
        Socket socket;
        ev::io incomingIpc;

        State(ev::loop_ref loop, Handler onRequest)
        : loop(loop)
        , onRequest(std::move(onRequest))
        , path(socketPath(getpid(), true))
        , socket { openSocket(true) }
        , incomingIpc(loop) {
            const auto addr = address(this->path);
            /* a crashed daemon may have left a socket behind before its PID was reused. */
            unlink(this->path.c_str());
            if (bind(this->socket.fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
                throw std::system_error(errno, std::generic_category(), "bind daemon socket");
            }
            if (listen(this->socket.fd, SOMAXCONN) < 0) {
                const int error = errno;
                unlink(this->path.c_str());
                throw std::system_error(error, std::generic_category(), "listen on daemon socket");
            }
            this->incomingIpc.set<State, &State::Accept>(this);
            this->incomingIpc.start(this->socket.fd, ev::READ);
        }

        ~State() { unlink(this->path.c_str()); }

        /* watch each client separately so a slow reader cannot stall SDK dispatch. */
        struct Client {
            ev::io watcher;
            State& owner;
            std::string request;
            std::string reply;
            size_t sent {};
            int fd;

            Client(State& owner, int fd)
            : watcher(owner.loop)
            , owner(owner)
            , fd(fd) {
                this->watcher.set<Client, &Client::Exchange>(this);
                this->watcher.start(fd, ev::READ);
            }
            ~Client() {
                this->watcher.stop();
                close(this->fd);
            }

            void Exchange(ev::io&, int events) {
                if (events & ev::READ) {
                    constexpr size_t maxCommandLength = 128;
                    char buffer[maxCommandLength + 1];
                    const auto count = recv(this->fd, buffer, sizeof(buffer), 0);
                    if (count > 0) {
                        const std::string_view bytes(buffer, static_cast<size_t>(count));
                        const auto end = bytes.find('\n');
                        this->request.append(bytes.substr(0, end));
                        if (this->request.size() > maxCommandLength) {
                            this->reply = "-command too long\n";
                        }
                        else if (end == std::string_view::npos) {
                            return;
                        }
                        else {
                            const auto response = this->owner.onRequest(this->request);
                            this->reply = (response.success ? "+" : "-") + response.text;
                        }
                        this->watcher.stop();
                        this->watcher.start(this->fd, ev::WRITE);
                        return;
                    }
                    if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
                        return;
                    }
                }
                else if (events & ev::WRITE) {
                    const auto count =
                        send(this->fd, this->reply.data() + this->sent, this->reply.size() - this->sent, MSG_NOSIGNAL);
                    if (count > 0) {
                        this->sent += static_cast<size_t>(count);
                        if (this->sent < this->reply.size()) {
                            return;
                        }
                    }
                    else if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
                        return;
                    }
                }
                this->owner.clients.erase(this->fd);
            }
        };

        std::map<int, Client> clients;

        void Accept(ev::io&, int) {
            Socket client { accept(this->socket.fd, nullptr, nullptr) };
            if (client.fd >= 0 && configure(client.fd, true)) {
                this->clients.try_emplace(client.fd, *this, client.fd);
                client.fd = -1;
            }
        }
    };

    Listener::Listener(ev::loop_ref loop, Handler onRequest)
    : state(std::make_unique<State>(loop, std::move(onRequest))) {
    }

    Listener::~Listener() = default;

    Reply sendRequest(pid_t pid, std::string_view request) {
        const auto addr = address(socketPath(pid, false));
        Socket socket { openSocket(false) };
        if (connect(socket.fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
            throw std::system_error(errno, std::generic_category(), "connect to musikcubed");
        }
        const auto line = std::string(request) + '\n';
        std::string_view remaining(line);
        while (!remaining.empty()) {
            const auto count = send(socket.fd, remaining.data(), remaining.size(), MSG_NOSIGNAL);
            if (count < 0 && errno == EINTR) {
                continue;
            }
            if (count <= 0) {
                throw std::system_error(errno, std::generic_category(), "send daemon command");
            }
            remaining.remove_prefix(static_cast<size_t>(count));
        }

        std::string reply;
        char buffer[4096];
        for (;;) {
            const auto count = read(socket.fd, buffer, sizeof(buffer));
            if (count == 0) {
                break;
            }
            if (count < 0) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::system_error(errno, std::generic_category(), "read daemon reply");
            }
            reply.append(buffer, static_cast<size_t>(count));
        }
        if (reply.empty() || (reply.front() != '+' && reply.front() != '-')) {
            throw std::runtime_error("invalid daemon reply");
        }
        return { .success = reply.front() == '+', .text = reply.substr(1) };
    }
}
