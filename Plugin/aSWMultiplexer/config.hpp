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
bool IsPluginProtected(const std::string& pluginName);
