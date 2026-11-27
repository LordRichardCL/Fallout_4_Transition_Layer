#include "pch.h"
#include "log.hpp"
#include "mapping.hpp"
#include "injector.hpp"
#include "config.hpp"
#include "csv_loader.hpp"
#include "scanner.hpp"
#include "relocations.hpp"
#include "identity.h"
#include "diagnostics.h"
#include "loadorder.hpp"
#include "runtime_hooks.hpp"
#include "utils.hpp"
#include "visibility.hpp"

#include <f4se/PluginAPI.h>
#include <f4se_common/f4se_version.h>
#include "F4SE_Types.h"

#include <windows.h>
#include <iostream>
#include <fstream>
#include <unordered_map>
#include <string>
#include <algorithm>
#include <cctype>

// ============================================================================
// Version
// ============================================================================

#define ASWMX_VERSION_MAJOR 1
#define ASWMX_VERSION_MINOR 2
#define ASWMX_VERSION_PATCH 0
static constexpr UInt32 kPluginVersion =
    (ASWMX_VERSION_MAJOR << 24) | (ASWMX_VERSION_MINOR << 16) | (ASWMX_VERSION_PATCH << 8);

// ============================================================================
// Globals
// ============================================================================

F4SEInterface* g_f4se = nullptr;
bool g_consoleActive = false;

// The slot descriptor must outlive F4SEPlugin_Load: the injection context and
// diagnostics keep pointers into it. (It used to be a local variable.)
static SlotDescriptor g_slot;
static std::vector<CSVSlot> g_csvSlots;

// ============================================================================
// Console integration
// ============================================================================

static void InitializeConsoleIfEnabled()
{
    if (!g_showConsole || g_consoleActive)
        return;

    if (!AllocConsole()) {
        logf("Console: AllocConsole failed, falling back to file logging only.");
        return;
    }

    FILE* fpOut = nullptr;
    FILE* fpErr = nullptr;

    freopen_s(&fpOut, "CONOUT$", "w", stdout);
    freopen_s(&fpErr, "CONOUT$", "w", stderr);

    g_consoleActive = true;

    // Closing a console window created with AllocConsole terminates the whole
    // game process, so remove the close button.
    if (HWND hwnd = GetConsoleWindow()) {
        if (HMENU menu = GetSystemMenu(hwnd, FALSE))
            DeleteMenu(menu, SC_CLOSE, MF_BYCOMMAND);
    }

    std::cout << "=== aSWMultiplexer Console Initialized ===" << std::endl;
    std::cout << "[Multiplexer] Console logging ENABLED (bShowConsole=1)." << std::endl;
    std::cout << std::endl;
}

#define CONSOLEF(msg)                       \
    do {                                    \
        if (g_consoleActive) {              \
            std::cout << msg << std::endl;  \
        }                                   \
    } while (0)

// Log to file and console in one call.
#define STEP(msg)                           \
    do {                                    \
        const std::string _m = (msg);       \
        logf("%s", _m.c_str());             \
        CONSOLEF(_m);                       \
    } while (0)

// ============================================================================
// Alias loader ([Aliases] section of slot.cfg)
// ============================================================================

static void LoadAliasesFromSlotCfg()
{
    g_pluginAliasMap.clear();

    const std::string cfgPath = MultiplexerFile("slot.cfg").string();

    std::ifstream in(cfgPath);
    if (!in) {
        logf("Alias loader: slot.cfg not found at '%s' - no aliases loaded.", cfgPath.c_str());
        return;
    }

    std::string line;
    bool inAliasesSection = false;
    std::size_t aliasCount = 0;

    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#')
            continue;

        if (line[0] == '[') {
            inAliasesSection = iequals(line, "[Aliases]");
            continue;
        }

        if (!inAliasesSection)
            continue;

        std::size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;

        std::string original = trim(line.substr(0, eq));
        std::string dummy = trim(line.substr(eq + 1));

        if (original.empty() || dummy.empty())
            continue;

        g_pluginAliasMap[to_lower(original)] = dummy;
        aliasCount++;
    }

    logf("Alias loader: Loaded %zu alias mappings from slot.cfg.", aliasCount);

    if (g_consoleActive && aliasCount > 0 && g_debugLogging) {
        CONSOLEF("[Aliases] Loaded " + std::to_string(aliasCount) + " alias mappings from slot.cfg:");
        for (const auto& kv : g_pluginAliasMap) {
            CONSOLEF("  " + kv.first + " -> " + kv.second);
        }
    }
}

// ============================================================================
// F4SE Plugin Query
// ============================================================================

extern "C" __declspec(dllexport)
bool F4SEPlugin_Query(const F4SEInterface* f4se, PluginInfo* info)
{
    info->infoVersion = PluginInfo::kInfoVersion;
    info->name = "aSWMultiplexer";
    info->version = kPluginVersion;

    if (f4se->isEditor) {
        logf("Loaded in Creation Kit - aborting.");
        return false;
    }

    // Hook addresses are specific to one executable. Refuse to load on any
    // other runtime rather than patch the wrong code (Next-Gen etc.).
    if (f4se->runtimeVersion != RUNTIME_VERSION_1_10_163) {
        logf("Unsupported runtime version %08X (expected %08X, 1.10.163) - not loading.",
            f4se->runtimeVersion, RUNTIME_VERSION_1_10_163);
        return false;
    }

    g_f4se = const_cast<F4SEInterface*>(f4se);

    logf("F4SEPlugin_Query successful.");
    return true;
}

// ============================================================================
// F4SE Plugin Load
//
// Pipeline:
//   config -> load order -> CSV -> slot.cfg -> per-module preparation ->
//   record scan + form maps -> rewrite table -> hooks -> (stub) injection
//
// Every failure below is non-fatal: the plugin returns true and stays inert
// rather than returning false after code has already been patched.
// ============================================================================

extern "C" __declspec(dllexport)
bool F4SEPlugin_Load(const F4SEInterface* f4se)
{
    g_f4se = const_cast<F4SEInterface*>(f4se);

    clear_log();
    logf("aSWMultiplexer %d.%d.%d loading...", ASWMX_VERSION_MAJOR, ASWMX_VERSION_MINOR, ASWMX_VERSION_PATCH);
    logf("Game folder: %s", GameRootDir().string().c_str());

    // Config must be read before the console decision (it used to be the
    // other way round, so bShowConsole never had any effect).
    LoadConfig();
    InitializeConsoleIfEnabled();

    Identity_Initialize();
    Diagnostics_Initialize();

    CONSOLEF("=== aSWMultiplexer Initialization ===");
    CONSOLEF(std::string("  Debug Logging: ") + (g_debugLogging ? "ENABLED" : "DISABLED"));
    CONSOLEF(std::string("  ESL Debug: ") + (g_eslDebug ? "YES" : "NO"));
    CONSOLEF(std::string("  Scan On Startup: ") + (g_scanOnStartup ? "YES" : "NO"));
    CONSOLEF(std::string("  CSV Path: '") + g_csvPath + "'");

    if (!g_scanOnStartup) {
        STEP("ScanOnStartup=0 - skipping record scanning. Plugin is inactive.");
        Diagnostics_Finalize();
        return true;
    }

    // ------------------------------------------------------------
    // Load order
    // ------------------------------------------------------------
    STEP("[Step 1/6] Resolving runtime load order...");
    if (!GetLoadOrder().Build())
        STEP("WARNING: plugins.txt could not be read; module indices may be incomplete.");
    if (g_debugLogging)
        GetLoadOrder().DumpToLog();

    // ------------------------------------------------------------
    // CSV loading
    // ------------------------------------------------------------
    STEP("[Step 2/6] Loading CSV dummy-slot mapping...");
    if (!load_csv_slots(g_csvPath, g_csvSlots)) {
        STEP("ERROR: Failed to load CSV slots from '" + g_csvPath + "'. Run csvbuilder.exe. Plugin is inactive.");
        Diagnostics_Finalize();
        return true;
    }
    STEP("Loaded " + std::to_string(g_csvSlots.size()) + " CSV dummy slot entries.");

    // ------------------------------------------------------------
    // Slot configuration + aliases
    // ------------------------------------------------------------
    STEP("[Step 3/6] Loading slot configuration...");
    if (!load_slot_config(g_slot)) {
        STEP("ERROR: Failed to load slot configuration. Plugin is inactive.");
        Diagnostics_Finalize();
        return true;
    }
    LoadAliasesFromSlotCfg();
    Diagnostics_RunValidator();

    // ------------------------------------------------------------
    // Module preparation (header, load order, routing, exclusions)
    // ------------------------------------------------------------
    STEP("[Step 4/6] Preparing " + std::to_string(g_slot.modules.size()) + " modules...");
    prepare_modules(g_slot, g_csvSlots);
    mount_archives(g_slot);

    // ------------------------------------------------------------
    // Record scan + form maps
    // ------------------------------------------------------------
    STEP("[Step 5/6] Scanning records and building form ID maps...");
    build_form_maps(g_slot);

    // Publish the rewrite table, then hook. The hook reads the table, so the
    // table must be complete before any lookup can reach it.
    InitInjectionContext(g_slot, g_slot.modules);

    // ------------------------------------------------------------
    // Hooks
    // ------------------------------------------------------------
    STEP("[Step 6/6] Installing runtime hooks...");
    if (InitRuntimeHooks())
        STEP("Runtime FormID rewrite ACTIVE (" + std::to_string(GetRewriteTableSize()) + " FormIDs).");
    else
        STEP("Runtime FormID rewrite INACTIVE (see Multiplexer.log for the reason).");

    // ------------------------------------------------------------
    // Injection (stub) + reports
    // ------------------------------------------------------------
    inject_records(g_slot, g_csvSlots);

    if (g_debugLogging)
        DumpVisibilitySnapshotToLog(BuildVisibilitySnapshot(g_slot, g_slot.modules));

    Diagnostics_Finalize();

    STEP("=== aSWMultiplexer initialization complete. ===");
    CONSOLEF("Note: do not close this window - it belongs to the game process.");

    return true;
}
