#pragma once

#include <string>

/* uses a file lock to ensure only one daemon instance runs at a time. */
class DaemonLock {
public:
    explicit DaemonLock(std::string path);
    DaemonLock(const DaemonLock&) = delete;
    ~DaemonLock();

    DaemonLock& operator=(const DaemonLock&) = delete;

    bool Acquired() const { return this->fd != -1; }
    void Publish();

private:
    const std::string path;
    int fd { -1 };
    bool published {};
};
