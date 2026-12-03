/* holds the ownership lock and publishes the daemon PID when startup succeeds. */
#include "lock.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>
#include <utility>

DaemonLock::DaemonLock(std::string path)
: path(std::move(path)) {
    const auto guard = this->path + ".guard";
    this->fd = open(guard.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (this->fd == -1) {
        throw std::runtime_error("could not open daemon ownership lock");
    }

    if (flock(this->fd, LOCK_EX | LOCK_NB) == -1) {
        const auto error = errno;
        close(this->fd);
        this->fd = -1;
        if (error != EWOULDBLOCK) {
            throw std::runtime_error("could not acquire daemon ownership lock");
        }
    }
    else if (unlink(this->path.c_str()) == -1 && errno != ENOENT) {
        close(this->fd);
        throw std::runtime_error("could not clear stale daemon PID file");
    }
}

DaemonLock::~DaemonLock() {
    if (this->fd != -1) {
        if (this->published) {
            unlink(this->path.c_str());
        }
        close(this->fd);
    }
}

void DaemonLock::Publish() {
    const auto staging = this->path + ".pid";
    const int output = open(staging.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (output == -1) {
        throw std::runtime_error("could not open daemon PID file");
    }

    const auto pid = std::to_string(getpid());
    const auto count = write(output, pid.data(), pid.size());
    close(output);
    if (count != static_cast<ssize_t>(pid.size()) || rename(staging.c_str(), this->path.c_str()) == -1) {
        unlink(staging.c_str());
        throw std::runtime_error("could not publish daemon PID file");
    }
    this->published = true;
}
