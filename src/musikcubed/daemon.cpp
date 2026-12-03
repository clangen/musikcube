/* owns daemon startup and shutdown, including the process lock, fork, and readiness handshake. */
#include "daemon.h"
#include "lock.h"
#include "loop.h"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static const char* DEFAULT_LOCKFILE = "/tmp/musikcubed.lock";
static const char* LOCKFILE_OVERRIDE = "MUSIKCUBED_LOCKFILE_OVERRIDE";
static const pid_t NOT_RUNNING = (pid_t) -1;

std::string lockfilePath() {
    std::string result = DEFAULT_LOCKFILE;
    const char* userLock = std::getenv(LOCKFILE_OVERRIDE);
    if (userLock && *userLock) {
        result = userLock;
    }
    return result;
}

int stopDaemon() {
    pid_t pid = runningDaemonPid();
    if (pid == NOT_RUNNING) {
        std::cout << "\n  musikcubed is not running\n\n";
    }
    else {
        std::cout << "\n  stopping musikcubed...";
        kill(pid, SIGTERM);
        int count = 0;
        bool dead = false;
        while (!dead && count++ < 7) { /* try for 7 seconds */
            if (runningDaemonPid() == pid) {
                std::cout << ".";
                std::cout.flush();
                usleep(500000);
            }
            else {
                dead = true;
            }
        }
        std::cout << (dead ? " success" : " failed") << "\n\n";
        if (!dead) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

pid_t runningDaemonPid() {
    const auto path = lockfilePath();
    const auto guard = path + ".guard";
    const int fd = open(guard.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd == -1) {
        return NOT_RUNNING;
    }

    const bool owned = flock(fd, LOCK_SH | LOCK_NB) == -1 && errno == EWOULDBLOCK;
    close(fd);
    if (!owned) {
        return NOT_RUNNING;
    }

    std::ifstream lock(path);
    if (lock.good()) {
        pid_t pid {};
        if ((lock >> pid) && pid > 0 && kill(pid, 0) == 0) {
            return pid;
        }
    }
    return NOT_RUNNING;
}

/* The parent waits for a readiness byte. Any startup failure closes the pipe. */
static int initDaemon() {
    int readyPipe[2];
    if (pipe(readyPipe) == -1) {
        throw std::runtime_error("could not create daemon startup pipe");
    }

    const pid_t pid = fork();
    if (pid == -1) {
        close(readyPipe[0]);
        close(readyPipe[1]);
        throw std::runtime_error("could not fork daemon");
    }

    if (pid > 0) {
        close(readyPipe[1]);
        char ready;
        ssize_t count;
        do {
            count = read(readyPipe[0], &ready, sizeof(ready));
        } while (count == -1 && errno == EINTR);
        close(readyPipe[0]);
        if (count != sizeof(ready)) {
            std::cerr << "musikcubed failed to start\n";
            exit(EXIT_FAILURE);
        }
        exit(EXIT_SUCCESS);
    }

    close(readyPipe[0]);
    umask(0);

    const int device = open("/dev/null", O_RDWR);
    if (setsid() == -1 || chdir("/") == -1 || device == -1 || dup2(device, STDIN_FILENO) == -1 ||
        dup2(device, STDOUT_FILENO) == -1 || dup2(device, STDERR_FILENO) == -1)
    {
        close(readyPipe[1]);
        exit(EXIT_FAILURE);
    }

    if (device > STDERR_FILENO) {
        close(device);
    }

    return readyPipe[1];
}

int startDaemon(bool foreground) {
    int result = EXIT_FAILURE;
    int readyWriteFd = -1;
    try {
        const auto lockPath = std::filesystem::absolute(lockfilePath()).string();
        DaemonLock lock(lockPath);
        if (!lock.Acquired()) {
            std::cerr << "\n  musikcubed is already starting or running\n";
            return foreground || runningDaemonPid() != NOT_RUNNING ? EXIT_SUCCESS : EXIT_FAILURE;
        }

        /* Keep ownership across fork while the parent waits for readiness. */
        if (!foreground) {
            readyWriteFd = initDaemon();
        }

        std::srand(static_cast<unsigned>(std::time(nullptr)));

        result = runDaemonLoop(lockPath, foreground, [&] {
            lock.Publish();
            if (foreground) {
                std::cout << "musikcubed ready" << std::endl;
            }
            else {
                const char ready = 1;
                const auto count = write(readyWriteFd, &ready, sizeof(ready));
                close(readyWriteFd);
                readyWriteFd = -1;
                if (count != sizeof(ready)) {
                    throw std::runtime_error("could not notify daemon starter");
                }
            }
        });
    }
    catch (const std::exception& error) {
        std::cerr << "musikcubed: " << error.what() << '\n';
    }

    if (readyWriteFd != -1) {
        close(readyWriteFd);
    }

    return result;
}
