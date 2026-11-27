#include "pch.h"
#include "config.hpp"
#include "log.hpp"
#include "relocations.hpp"
#include "utils.hpp"

#include <windows.h>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

// ------------------------------------------------------------
// Global configuration values
// ------------------------------------------------------------
bool g_debugLogging = false;
bool g_scanOnStartup = true;
bool g_eslDebug = false;
bool g_showConsole = false;
bool g_enableRuntimeRewrite = true;
bool g_writeSkippedModules = true;
bool g_autoRoute = true;
bool g_compileMode = true;
bool g_autoSetup = true;
bool g_verifySetup = true;
bool g_compileLightPlugins = false;
bool g_extendArchiveList = true;

std::string g_targetModule;
std::string g_csvPath;

std::uintptr_t g_lookupFormByIDRVA = Reloc::kLookupFormByID_RVA;
std::uintptr_t g_lookupModByNameRVA = 0;
std::uintptr_t g_getLoadedModIndexRVA = 0;
bool g_enableAliasHooks = false;

// ------------------------------------------------------------
// Protected plugin whitelist storage (lower-case names)
// ------------------------------------------------------------
static std::unordered_set<std::string> g_protectedPlugins;
static std::vector<std::filesystem::path> g_whitelistOverride;

void SetProtectedPluginWhitelistPaths(std::vector<std::filesystem::path> paths)
{
    g_whitelistOverride = std::move(paths);
}

static std::string IniPath()
{
    return MultiplexerFile("multiplexer.ini").string();
}

static std::string ReadIniString(const char* section, const char* key, const char* def)
{
    char buf[1024] = {};
    GetPrivateProfileStringA(section, key, def, buf, sizeof(buf), IniPath().c_str());

    // Strip trailing inline comments ("value ; comment")
    std::string v = buf;
    std::size_t sc = v.find(';');
    if (sc != std::string::npos)
        v.erase(sc);
    return trim(v);
}

static bool ReadIniBool(const char* section, const char* key, bool def)
{
    return GetPrivateProfileIntA(section, key, def ? 1 : 0, IniPath().c_str()) != 0;
}

// Accepts "0x1234ABCD", "1234ABCD" (hex) or empty (= default).
static std::uintptr_t ReadIniHex(const char* section, const char* key, std::uintptr_t def)
{
    std::string v = ReadIniString(section, key, "");
    if (v.empty())
        return def;

    try {
        return static_cast<std::uintptr_t>(std::stoull(v, nullptr, 16));
    }
    catch (...) {
        logf("Config: invalid hex value for [%s] %s = '%s' - using default.", section, key, v.c_str());
        return def;
    }
}

// ------------------------------------------------------------
// LoadConfig() - reads multiplexer.ini
// ------------------------------------------------------------
void LoadConfig()
{
    const std::string iniPath = IniPath();

    {
        std::ifstream probe(iniPath);
        if (!probe)
            logf("Config: %s not found - using defaults.", iniPath.c_str());
    }

    // Read booleans
    g_debugLogging = ReadIniBool("General", "bEnableDebugLogging", false);
    g_scanOnStartup = ReadIniBool("General", "bScanOnStartup", true);
    g_eslDebug = ReadIniBool("General", "bEnableESLDebug", false);
    g_showConsole = ReadIniBool("General", "bShowConsole", false);
    g_enableRuntimeRewrite = ReadIniBool("General", "bEnableRuntimeRewrite", true);
    g_writeSkippedModules = ReadIniBool("General", "bWriteSkippedModules", true);
    g_autoRoute = ReadIniBool("General", "bAutoRoute", true);
    g_compileMode = !iequals(ReadIniString("General", "sMode", "compile"), "redirect");
    g_autoSetup = ReadIniBool("General", "bAutoSetup", true);
    g_verifySetup = ReadIniBool("General", "bVerifySetupOnLaunch", true);
    g_compileLightPlugins = ReadIniBool("General", "bCompileLightPlugins", false);
    g_extendArchiveList = ReadIniBool("General", "bExtendArchiveList", true);

    // Read strings
    g_targetModule = ReadIniString("General", "sTargetModule", "");
    g_csvPath = ReadIniString("General", "sCSVPath", "");

    // If CSV path is empty, auto-fill default
    if (g_csvPath.empty()) {
        g_csvPath = MultiplexerFile("loadorder_mapped_filtered_clean.csv").string();
        logf("No CSV path specified in INI - using default: %s", g_csvPath.c_str());
    }

    // [Hooks]
    g_lookupFormByIDRVA = ReadIniHex("Hooks", "uLookupFormByIDRVA", Reloc::kLookupFormByID_RVA);
    g_enableAliasHooks = ReadIniBool("Hooks", "bEnableAliasHooks", false);
    g_lookupModByNameRVA = ReadIniHex("Hooks", "uLookupModByNameRVA", 0);
    g_getLoadedModIndexRVA = ReadIniHex("Hooks", "uGetLoadedModIndexRVA", 0);

    logf("Configuration loaded (%s):", iniPath.c_str());
    logf("  Debug Logging: %s", g_debugLogging ? "ENABLED" : "DISABLED");
    logf("  ESL Debug: %s", g_eslDebug ? "ENABLED" : "DISABLED");
    logf("  Show Console: %s", g_showConsole ? "YES" : "NO");
    logf("  Scan On Startup: %s", g_scanOnStartup ? "YES" : "NO");
    logf("  Target Module: '%s'", g_targetModule.empty() ? "<none>" : g_targetModule.c_str());
    logf("  Mode: %s", g_compileMode ? "COMPILE (launch-time compiler)" : "REDIRECT (legacy FormID hook)");
    logf("  Routing: %s", g_autoRoute ? "AUTOMATIC (live load order)" : "CSV + slot.cfg");
    logf("  Runtime setup fallback: %s, verify on launch: %s", g_autoSetup ? "ON" : "OFF", g_verifySetup ? "ON" : "OFF");
    logf("  CSV Path: '%s'%s", g_csvPath.c_str(), g_autoRoute ? " (unused)" : "");
    logf("  Runtime Rewrite: %s", g_enableRuntimeRewrite ? "ENABLED" : "DISABLED");
    logf("  Write Skipped Modules: %s", g_writeSkippedModules ? "ENABLED" : "DISABLED");
    logf("  LookupFormByID RVA: 0x%llX", static_cast<unsigned long long>(g_lookupFormByIDRVA));
    logf("  Alias Hooks: %s (LookupModByName=0x%llX, GetLoadedModIndex=0x%llX)",
        g_enableAliasHooks ? "ENABLED" : "DISABLED",
        static_cast<unsigned long long>(g_lookupModByNameRVA),
        static_cast<unsigned long long>(g_getLoadedModIndexRVA));

    // Load protected plugin whitelist
    LoadProtectedPluginWhitelist();
}

// ------------------------------------------------------------
// Minimal JSON scanner for protected_plugins.json
//
// The old extractor took every quoted string containing a '.', so a
// "reason" value such as "Needed by F4SE plugin X.dll" became a protected
// "plugin", and escaped quotes broke the parse. We now collect only strings
// that look like plugin filenames (.esp/.esm/.esl), handle escapes, and
// compare case-insensitively. Both object keys and array values work:
//
//   { "protected": ["A.esp", "B.esm"] }
//   { "A.esp": { "reason": "..." } }
// ------------------------------------------------------------

static std::string ReadFileToString(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
        return "";

    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

static std::vector<std::string> ExtractPluginNames(const std::string& json)
{
    std::vector<std::string> names;

    std::size_t i = 0;
    while (i < json.size())
    {
        if (json[i] != '"') {
            ++i;
            continue;
        }

        std::string value;
        ++i;
        while (i < json.size() && json[i] != '"') {
            if (json[i] == '\\' && i + 1 < json.size()) {
                value.push_back(json[i + 1]);
                i += 2;
                continue;
            }
            value.push_back(json[i++]);
        }
        ++i; // closing quote

        value = trim(value);
        if (iends_with(value, ".esp") || iends_with(value, ".esm") || iends_with(value, ".esl"))
            names.push_back(to_lower(value));
    }

    return names;
}

// ------------------------------------------------------------
// LoadProtectedPluginWhitelist()
// ------------------------------------------------------------
void LoadProtectedPluginWhitelist()
{
    g_protectedPlugins.clear();

    // csvbuilder.exe reads Multiplexer\protected_plugins.json; earlier plugin
    // builds read Multiplexer\extern\Whitelist\protected_plugins.json.
    // Accept both so the two tools always agree.
    std::vector<std::filesystem::path> candidates = {
        MultiplexerFile("protected_plugins.json"),
        MultiplexerDir() / "extern" / "Whitelist" / "protected_plugins.json",
    };
    if (!g_whitelistOverride.empty())
        candidates = g_whitelistOverride;

    bool anyFound = false;
    for (const auto& path : candidates) {
        std::string json = ReadFileToString(path);
        if (json.empty())
            continue;

        anyFound = true;
        for (auto& name : ExtractPluginNames(json))
            g_protectedPlugins.insert(std::move(name));

        logf("Protected plugin whitelist read from: %s", path.string().c_str());
    }

    if (!anyFound)
        logf("Protected plugin whitelist: no protected_plugins.json found (optional).");

    logf("Protected plugin whitelist loaded: %zu entries", g_protectedPlugins.size());
}

// ------------------------------------------------------------
// IsPluginProtected()
// ------------------------------------------------------------
bool IsPluginProtected(const std::string& pluginName)
{
    return g_protectedPlugins.find(to_lower(pluginName)) != g_protectedPlugins.end();
}
