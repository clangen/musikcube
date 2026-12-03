#pragma once

#include <string>
#include <sys/types.h>

std::string lockfilePath();
pid_t runningDaemonPid();
int startDaemon(bool foreground);
int stopDaemon();
