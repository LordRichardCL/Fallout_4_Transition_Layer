#pragma once

#include <cstdint>
#include <string>

// ------------------------------------------------------------
// Global configuration flags
// ------------------------------------------------------------
extern bool g_debugLogging;
extern bool g_scanOnStartup;
extern std::string g_targetModule;
extern std::string g_csvPath;

// ESL-specific debug logging
extern bool g_eslDebug;

// Console visibility toggle
extern bool g_showConsole;

// Runtime FormID rewrite toggle (Safety Layer)
extern bool g_enableRuntimeRewrite;

// Write SkippedModules.txt toggle
extern bool g_writeSkippedModules;

// Decide routing at launch from the live load order (default). When off,
// the CSV + slot.cfg produced by csvbuilder.exe are used instead.
extern bool g_autoRoute;

// sMode=compile (default): compile routed plugins into the dummy plugins at
// launch and serve them through file redirection (no game addresses).
// sMode=redirect: legacy LookupFormByID redirection (needs [Hooks]).
extern bool g_compileMode;

// bAutoSetup=1 (default): when no valid setup exists, the plugin performs it
// at game start (runtime fallback for users who never run the CSV Builder).
extern bool g_autoSetup;
// bVerifySetupOnLaunch=1 (default): a completed setup is re-checked against
// the mod list at each launch; 0 trusts the flag completely.
extern bool g_verifySetup;
// bCompileLightPlugins=0 (default): ESL / ESL-flagged plugins are not
// compiled - they use no full load-order slot, so compiling them gains nothing.
extern bool g_compileLightPlugins;
// bExtendArchiveList=1 (default): the archive list may grow past the game's
// 1,023-character limit; the plugin supplies the full list at runtime.
extern bool g_extendArchiveList;

// ------------------------------------------------------------
// [Hooks] section
// ------------------------------------------------------------
// Relative virtual addresses (offset from the Fallout4.exe base) of the
// functions to detour. 0 = do not install that hook.
// These are game-version specific; see multiplexer.ini for details.
extern std::uintptr_t g_lookupFormByIDRVA;
extern std::uintptr_t g_lookupModByNameRVA;
extern std::uintptr_t g_getLoadedModIndexRVA;

// Plugin-name alias hooks (LookupModByName / GetLoadedModIndex).
// Off by default: see multiplexer.ini.
extern bool g_enableAliasHooks;

// ------------------------------------------------------------
// Load configuration from INI
// ------------------------------------------------------------
void LoadConfig();

// ------------------------------------------------------------
// Protected plugin whitelist API
// ------------------------------------------------------------
void LoadProtectedPluginWhitelist();

// CSV Builder: read the whitelist from these files instead of the defaults
// (the copies that win in an MO2 profile). Empty = defaults.
#include <filesystem>
#include <vector>
void SetProtectedPluginWhitelistPaths(std::vector<std::filesystem::path> paths);
bool IsPluginProtected(const std::string& pluginName);
