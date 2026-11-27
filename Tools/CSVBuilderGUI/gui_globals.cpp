// Globals the shared core expects from the DLL's Plugin.cpp / runtime_hooks.cpp.
// The CSV Builder has no console window and no alias hooks.
#include "pch.h"
#include <string>
#include <unordered_map>

bool g_consoleActive = false;
std::unordered_map<std::string, std::string> g_pluginAliasMap;
