#include "pch.h"
#include "identity.h"
#include "log.hpp"
#include "utils.hpp"

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

static std::unordered_set<std::string> g_systemDependentPlugins;

// ----------------------------------------------------------------------------
// DLL reference scan
//
// Old implementation problems:
//   * the chunk-overlap logic copied bytes from *after* the data just read
//     and then overwrote them with the next read, so names spanning a 4 KB
//     boundary were missed;
//   * every DLL was re-read from disk once per plugin (P x D full reads);
//   * extension checks were case-sensitive and ignored .esm;
//   * directory_iterator threw (and crashed the game) if a folder was missing.
//
// Now each DLL is read once, lower-cased, and searched for every name.
// Wide (UTF-16) occurrences are also detected because many DLLs store
// strings as wchar_t.
// ----------------------------------------------------------------------------

static bool ReadWholeFileLower(const fs::path& path, std::string& out)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        return false;

    const std::streamoff size = file.tellg();
    if (size <= 0 || size > 512ll * 1024 * 1024)
        return false;

    out.resize(static_cast<std::size_t>(size));
    file.seekg(0);
    file.read(&out[0], size);
    if (!file)
        return false;

    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return true;
}

static std::string Widen(const std::string& ascii)
{
    std::string w;
    w.reserve(ascii.size() * 2);
    for (char c : ascii) {
        w.push_back(c);
        w.push_back('\0');
    }
    return w;
}

static HMODULE OwnModule()
{
    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&OwnModule), &h);
    return h;
}

static void ScanDLLsForPluginReferences()
{
    const fs::path dataDir = DataDir();
    const fs::path dllFolder = dataDir / "F4SE" / "Plugins";

    // Our own DLL contains plugin names as string literals; never scan it.
    fs::path ownDll;
    {
        wchar_t buf[MAX_PATH * 2] = {};
        if (GetModuleFileNameW(OwnModule(), buf, static_cast<DWORD>(std::size(buf))))
            ownDll = fs::path(buf);
    }

    // Collect plugin names from Data folder (not recursive)
    std::vector<std::string> pluginNames;
    std::error_code ec;
    for (fs::directory_iterator it(dataDir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        std::error_code fec;
        if (!it->is_regular_file(fec))
            continue;

        const std::string name = it->path().filename().string();
        if (iends_with(name, ".esp") || iends_with(name, ".esm") || iends_with(name, ".esl"))
            pluginNames.push_back(to_lower(name));
    }

    std::size_t dllCount = 0;
    std::string content;

    ec.clear();
    for (fs::directory_iterator it(dllFolder, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        std::error_code fec;
        if (!it->is_regular_file(fec))
            continue;

        const fs::path& dllPath = it->path();
        if (!iends_with(dllPath.filename().string(), ".dll"))
            continue;

        if (!ownDll.empty() && fs::equivalent(dllPath, ownDll, fec))
            continue;

        if (!ReadWholeFileLower(dllPath, content))
            continue;

        ++dllCount;
        for (const auto& plugin : pluginNames) {
            if (g_systemDependentPlugins.count(plugin))
                continue;

            if (content.find(plugin) != std::string::npos ||
                content.find(Widen(plugin)) != std::string::npos)
            {
                g_systemDependentPlugins.insert(plugin);
                logf("Identity: '%s' is referenced by %s", plugin.c_str(),
                    dllPath.filename().string().c_str());
            }
        }
    }

    logf("Identity: scanned %zu DLLs against %zu plugins.", dllCount, pluginNames.size());
}

void Identity_Initialize()
{
    g_systemDependentPlugins.clear();

    // Hardcoded known system mods
    g_systemDependentPlugins.insert(to_lower("Rusty Face Fix.esp"));
    g_systemDependentPlugins.insert(to_lower("LooksMenu.esp"));

    // Auto-detect DLL references
    ScanDLLsForPluginReferences();

    logf("Identity: %zu system-dependent plugins.", g_systemDependentPlugins.size());
}

bool IsSystemDependentCall(const char* pluginName)
{
    if (!pluginName)
        return false;

    return g_systemDependentPlugins.count(to_lower(pluginName)) > 0;
}
