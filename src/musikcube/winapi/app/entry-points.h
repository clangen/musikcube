#pragma once
#include <string>

class PlayerInstance;

int RunMainWindow(PlayerInstance& player, int show, bool indexer, std::wstring remoteHost);
int RunUri(std::wstring source);
