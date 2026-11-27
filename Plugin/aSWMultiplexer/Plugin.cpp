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

#include "autoroute.hpp"
#include "f4se_abi.hpp"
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

using f4se_abi::F4SEInterface;
using f4se_abi::F4SEMessagingInterface;
using f4se_abi::PluginInfo;

const F4SEInterface* g_f4se = nullptr;
bool g_consoleActive = false;

static f4se_abi::PluginHandle g_pluginHandle = f4se_abi::kPluginHandleInvalid;
static AutoRouteSummary g_routeSummary;
static bool g_pipelineRan = false;
static bool g_pluginsTxtRead = false;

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
// Status report (Multiplexer_Status.txt)
//
// One plain-language file a user can open (or attach to a bug report) that
// says what the plugin did this launch and what, if anything, they need to
// do. Written at load and updated at GameDataReady with the hook counters.
// ============================================================================

static void WriteStatusReport(const char* phase)
{
    std::ofstream out(MultiplexerFile("Multiplexer_Status.txt"), std::ios::out | std::ios::trunc);
    if (!out)
        return;

    std::vector<std::string> todo;

    out << "aSWMultiplexer " << ASWMX_VERSION_MAJOR << "." << ASWMX_VERSION_MINOR << "." << ASWMX_VERSION_PATCH
        << " - status (" << phase << ")\n";
    out << "Game folder: " << GameRootDir().string() << "\n\n";

    // Load order
    const LoadOrder& lo = GetLoadOrder();
    out << "[Load order]\n";
    out << "  Active plugins: " << lo.Entries().size()
        << (g_pluginsTxtRead ? "" : "  (plugins.txt could not be read!)") << "\n";
    if (!g_pluginsTxtRead)
        todo.push_back("Start the game through F4SE from your mod manager so plugins.txt is available.");

    // Dummy plugins
    std::size_t present = 0, active = 0;
    std::vector<std::string> notActive;
    for (const auto& d : DummySlots()) {
        const bool inData = !find_plugin_path(d.name).empty();
        const bool isActive = lo.Find(d.name) != nullptr;
        present += inData ? 1 : 0;
        active += isActive ? 1 : 0;
        if (!isActive)
            notActive.push_back(std::string(d.name) + (inData ? " (installed, not enabled)" : " (not installed)"));
    }
    out << "\n[Dummy plugins]\n";
    out << "  Installed: " << present << "/" << DummySlots().size()
        << "   Enabled: " << active << "/" << DummySlots().size() << "\n";
    for (const auto& n : notActive)
        out << "    - " << n << "\n";
    if (active == 0)
        todo.push_back("Install and enable the Dummy_*.esp plugins (any number; each category needs at least one).");

    // Routing
    out << "\n[Routing]  " << (g_autoRoute ? "automatic" : "CSV + slot.cfg") << "\n";
    if (g_autoRoute) {
        out << "  Plugins considered:        " << g_routeSummary.considered << "\n";
        out << "  Routed into dummies:       " << g_routeSummary.routed << "\n";
        out << "  Kept (worldspace):         " << g_routeSummary.worldspace << "\n";
        out << "  Kept (protected / DLL):    " << g_routeSummary.protectedOrSystem << "\n";
        out << "  Kept (nothing to map):     " << g_routeSummary.nothingToMap << "\n";
        out << "  Kept (no enabled dummy):   " << g_routeSummary.noDummyAvailable << "\n";
        if (g_routeSummary.noDummyAvailable)
            todo.push_back("Enable a Dummy plugin for every category listed as missing in Multiplexer.log.");
    }
    for (const auto& cs : g_csvSlots) {
        out << "  " << cs.dummyPlugin << " <- " << cs.sourceMods.size() << " plugin(s)\n";
        if (g_debugLogging)
            for (const auto& m : cs.sourceMods)
                out << "      " << m << "\n";
    }

    // Hook
    out << "\n[Runtime FormID rewrite]\n";
    out << "  FormIDs mapped: " << GetRewriteTableSize() << "\n";
    out << "  Hook: " << GetRuntimeHookStatus() << "\n";
    const RuntimeHookStats st = GetRuntimeHookStats();
    out << "  Lookups redirected: " << st.rewrites << "   Fell back to original: " << st.fallbacks << "\n";
    if (GetRewriteTableSize() > 0 && g_lookupFormByIDRVA == 0)
        todo.push_back("Set [Hooks] uLookupFormByIDRVA in multiplexer.ini to activate the runtime rewrite.");

    out << "\n[What to do]\n";
    if (!g_pipelineRan && g_scanOnStartup)
        todo.insert(todo.begin(), "Startup stopped early - see Multiplexer.log.");
    if (todo.empty())
        out << "  Nothing. Everything is set up.\n";
    for (const auto& t : todo)
        out << "  * " << t << "\n";

    out << "\nDetails: Multiplexer.log, diagnostics.txt, SkippedModules.txt (same folder).\n";
}

// ============================================================================
// F4SE messaging
// ============================================================================

static void OnF4SEMessage(F4SEMessagingInterface::Message* msg)
{
    if (!msg)
        return;

    if (msg->type == F4SEMessagingInterface::kGameDataReady) {
        const bool ready = msg->data != nullptr && *static_cast<bool*>(msg->data);
        if (!ready)
            return;

        const RuntimeHookStats st = GetRuntimeHookStats();
        logf("GameDataReady: %llu lookups redirected, %llu fell back to the original FormID.",
            static_cast<unsigned long long>(st.rewrites), static_cast<unsigned long long>(st.fallbacks));
        WriteStatusReport("after game data loaded");
    }
}

static void RegisterMessaging()
{
    if (!g_f4se || !g_f4se->QueryInterface || !g_f4se->GetPluginHandle)
        return;

    g_pluginHandle = g_f4se->GetPluginHandle();
    auto* messaging = static_cast<F4SEMessagingInterface*>(g_f4se->QueryInterface(f4se_abi::kInterfaceMessaging));
    if (!messaging || !messaging->RegisterListener) {
        logf("F4SE messaging interface unavailable - status report is written at load only.");
        return;
    }

    if (!messaging->RegisterListener(g_pluginHandle, "F4SE", &OnF4SEMessage))
        logf("F4SE messaging: RegisterListener failed.");
}

// ============================================================================
// F4SE Plugin Version (read by F4SE 0.7.x / Next Gen only)
// ============================================================================

extern "C" {
// Constant-initialised (no code runs before F4SE reads it), as in the
// Multiplexer Renewed recorder. No address/structure independence flags:
// this DLL patches game code, so F4SE 0.7.x must check compatibleVersions,
// which only lists 1.10.163 - Next Gen F4SE therefore declines it cleanly.
__declspec(dllexport) f4se_abi::F4SEPluginVersionData F4SEPlugin_Version = {
    f4se_abi::F4SEPluginVersionData::kVersion,
    kPluginVersion,
    "aSWMultiplexer",
    "Romewolf",
    0,
    0,
    { f4se_abi::kRuntime_1_10_163, 0 },
    0,
    0,
    0,
    { 0 },
};
}


// ============================================================================
// F4SE Plugin Query (Old Gen F4SE 0.6.x)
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
    // other runtime rather than patch the wrong code.
    if (f4se->runtimeVersion != f4se_abi::kRuntime_1_10_163) {
        logf("Unsupported runtime version %08X (expected %08X, 1.10.163) - not loading.",
            f4se->runtimeVersion, f4se_abi::kRuntime_1_10_163);
        return false;
    }

    g_f4se = f4se;

    logf("F4SEPlugin_Query successful.");
    return true;
}

// ============================================================================
// F4SE Plugin Load
//
// Pipeline:
//   config -> load order -> routing (automatic, or CSV + slot.cfg) ->
//   per-module preparation -> record scan + form maps -> rewrite table ->
//   hooks -> (stub) injection -> status report
//
// Every failure below is non-fatal: the plugin returns true and stays inert
// rather than returning false after code has already been patched.
// ============================================================================

static void RunPipeline()
{
    // ------------------------------------------------------------
    // Load order
    // ------------------------------------------------------------
    STEP("[Step 1/5] Resolving runtime load order...");
    g_pluginsTxtRead = GetLoadOrder().Build();
    if (!g_pluginsTxtRead)
        STEP("WARNING: plugins.txt could not be read; module indices may be incomplete.");
    if (g_debugLogging)
        GetLoadOrder().DumpToLog();

    // ------------------------------------------------------------
    // Routing
    // ------------------------------------------------------------
    if (g_autoRoute) {
        STEP("[Step 2/5] Routing plugins into dummy plugins (automatic)...");
        g_routeSummary = BuildAutoRouting(g_slot, g_csvSlots);
        STEP("Routed " + std::to_string(g_routeSummary.routed) + " plugins into " +
            std::to_string(g_csvSlots.size()) + " dummy plugins.");
    }
    else {
        STEP("[Step 2/5] Loading CSV + slot.cfg (bAutoRoute=0)...");
        if (!load_csv_slots(g_csvPath, g_csvSlots)) {
            STEP("ERROR: Failed to load '" + g_csvPath + "'. Run csvbuilder.exe or set bAutoRoute=1.");
            return;
        }
        if (!load_slot_config(g_slot)) {
            STEP("ERROR: Failed to load slot configuration.");
            return;
        }
        LoadAliasesFromSlotCfg();
    }
    Diagnostics_RunValidator();

    // ------------------------------------------------------------
    // Module preparation (header, load order, routing, exclusions)
    // ------------------------------------------------------------
    STEP("[Step 3/5] Preparing " + std::to_string(g_slot.modules.size()) + " modules...");
    prepare_modules(g_slot, g_csvSlots);
    mount_archives(g_slot);

    // ------------------------------------------------------------
    // Record scan + form maps, then publish the rewrite table. The hook
    // reads the table, so it must be complete before any lookup reaches it.
    // ------------------------------------------------------------
    STEP("[Step 4/5] Building form ID maps...");
    build_form_maps(g_slot);
    InitInjectionContext(g_slot, g_slot.modules);

    // ------------------------------------------------------------
    // Hooks
    // ------------------------------------------------------------
    STEP("[Step 5/5] Installing runtime hooks...");
    InitRuntimeHooks();
    STEP("Runtime FormID rewrite: " + GetRuntimeHookStatus() + " (" +
        std::to_string(GetRewriteTableSize()) + " FormIDs mapped).");

    // ------------------------------------------------------------
    // Injection (stub) + reports
    // ------------------------------------------------------------
    inject_records(g_slot, g_csvSlots);

    if (g_debugLogging)
        DumpVisibilitySnapshotToLog(BuildVisibilitySnapshot(g_slot, g_slot.modules));

    g_pipelineRan = true;
}

extern "C" __declspec(dllexport)
bool F4SEPlugin_Load(const F4SEInterface* f4se)
{
    g_f4se = f4se;

    clear_log();
    logf("aSWMultiplexer %d.%d.%d loading...", ASWMX_VERSION_MAJOR, ASWMX_VERSION_MINOR, ASWMX_VERSION_PATCH);
    logf("Game folder: %s", GameRootDir().string().c_str());

    // Config must be read before the console decision.
    LoadConfig();
    InitializeConsoleIfEnabled();
    RegisterMessaging();

    Identity_Initialize();
    Diagnostics_Initialize();

    CONSOLEF("=== aSWMultiplexer Initialization ===");
    CONSOLEF(std::string("  Debug Logging: ") + (g_debugLogging ? "ENABLED" : "DISABLED"));
    CONSOLEF(std::string("  Routing: ") + (g_autoRoute ? "automatic" : "CSV + slot.cfg"));

    if (g_scanOnStartup)
        RunPipeline();
    else
        STEP("ScanOnStartup=0 - plugin is inactive.");

    Diagnostics_Finalize();
    WriteStatusReport("at startup");

    STEP("=== aSWMultiplexer initialization complete (see Multiplexer_Status.txt). ===");
    CONSOLEF("Note: do not close this window - it belongs to the game process.");

    return true;
}
