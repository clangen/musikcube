#pragma once

#include <functional>
#include <string>

int runDaemonLoop(const std::string& lockPath, bool foreground, const std::function<void()>& ready);
