/* parses one command-line action and dispatches it to daemon startup or the running instance. */
#include "daemon.h"
#include "ipc.h"
#include "commands.h"
#include "musikcore/common/version.h"
#include <musikcube-revision.h>

#include <cstdlib>
#include <iostream>
#include <string_view>

static void printHelp(std::ostream& out) {
    out << "\n  musikcubed:\n"
           "    --start: start the daemon (default)\n"
           "    --foreground: start in the foreground\n"
           "    --stop: shut down the daemon\n"
           "    --running: check if the daemon is running\n"
           "    --status: show indexing, playback and current track details\n"
           "    --command=play|pause|play-pause|stop: control playback\n"
           "    --command=next|previous: skip tracks\n"
           "    --command=seek-forward|seek-back: seek 10 seconds\n"
           "    --command=volume <0-100>: set playback volume in percent\n"
           "    --version: print the version\n"
           "    --help: show this message\n\n"
           "  Send SIGUSR1 to rescan the library. For periodic scans, set\n"
           "  DaemonRescanIntervalSeconds in advanced settings and restart\n"
           "  musikcubed. The default of 0 disables periodic scans.\n\n";
}

static int request(std::string_view action) {
    const auto pid = runningDaemonPid();
    if (pid < 0) {
        std::cout << "  musikcubed is not running\n\n  lockfile: " << lockfilePath() << '\n';
        return EXIT_FAILURE;
    }
    const auto response = ipc::sendRequest(pid, action);
    (response.success ? std::cout : std::cerr) << response.text;
    return response.success ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(int argc, char** argv) {
    try {
        const std::string_view arg = argc == 1 ? "--start" : argv[1];
        if (argc <= 2) {
            if (arg == "--start" || arg == "--foreground") {
                std::cout << "\n  using lockfile at: " << lockfilePath() << '\n';
                if (arg == "--foreground") {
                    std::cout << "  musikcubed starting in the foreground...\n\n";
                }
                return startDaemon(arg == "--foreground");
            }
            if (arg == "--stop") {
                return stopDaemon();
            }
            if (arg == "--status") {
                return request(command::Status);
            }
            if (arg == "--running") {
                const auto pid = runningDaemonPid();
                if (pid > 0) {
                    std::cout << "\n  musikcubed is running with pid " << pid << "\n\n";
                }
                else {
                    std::cout << "\n  musikcubed is NOT running\n\n";
                }
                return EXIT_SUCCESS;
            }
            if (arg == "--help") {
                printHelp(std::cout);
                return EXIT_SUCCESS;
            }
            if (arg == "--version") {
                std::cout << "\n  musikcubed version: " << MUSIKCUBE_VERSION << " " << MUSIKCUBE_VERSION_COMMIT_HASH
                          << "\n\n";
                return EXIT_SUCCESS;
            }
        }

        constexpr std::string_view prefix = "--command=";
        if (argc <= 3 && arg.starts_with(prefix)) {
            std::string message(arg.substr(prefix.size()));
            if (argc == 3) {
                message += ' ';
                message += argv[2];
            }
            if (command::parsePlayback(message)) {
                return request(message);
            }
        }
        printHelp(std::cerr);
    }
    catch (const std::exception& error) {
        std::cerr << "musikcubed: " << error.what() << '\n';
    }
    return EXIT_FAILURE;
}
