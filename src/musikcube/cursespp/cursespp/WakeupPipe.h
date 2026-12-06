#pragma once

#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <unistd.h>

namespace cursespp {
    /* Lets the terminal loop sleep until a key is pressed or queued work is ready.
       Waiting for keyboard input alone can leave a finished library query sitting
       in the queue until the input timeout expires. This pipe lets the TUI show
       results promptly and still sleep between events when idle.

       The loop waits in poll() on both the keyboard and the pipe's read end
       (Descriptor()). When another thread queues work, Signal() writes one byte
       to the pipe. That wakes the loop even if nobody presses a key.
       The loop calls Drain() to clear the wakeups, then processes the queued work. */
    class WakeupPipe {
    public:
        WakeupPipe() {
            if (pipe(fds) != 0) {
                throw std::runtime_error("Could not open wakeup pipe");
            }

            for (const auto fd : fds) {
                if (fcntl(fd, F_SETFL, O_NONBLOCK) == -1 || fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
                    close(fds[0]);
                    close(fds[1]);
                    throw std::runtime_error("Could not configure wakeup pipe");
                }
            }
        }

        ~WakeupPipe() {
            close(fds[0]); close(fds[1]);
        }

        WakeupPipe(const WakeupPipe &) = delete;
        WakeupPipe &operator=(const WakeupPipe &) = delete;

        void Signal() const {
            const char byte = 0;
            /* A full pipe already has a pending wakeup. */
            while (write(fds[1], &byte, 1) < 0 && errno == EINTR) {}
        }

        int Descriptor() const {
            return fds[0];
        }

        void Drain() const {
            char bytes[128];
            ssize_t count;
            do {
                count = read(fds[0], bytes, sizeof(bytes));
            } while (count > 0 || (count < 0 && errno == EINTR));
        }

    private:
        int fds[2];
    };
}
