#pragma once

// ============================================================================
// Setup: the one procedure both entry points run
//
//   1. CSV Builder (preferred): the user runs it before starting the game.
//   2. Runtime fallback: the DLL runs it at game start when no valid setup
//      exists, so installing the mod and starting the game is enough.
//
// A setup:
//   * routes plugins and writes the CSV data (loadorder_mapped_filtered_clean.csv, slot.cfg)
//   * compiles eligible plugins into the Dummy_*.esp plugins and installs
//     them in Data (MO2: in overwrite, which wins over the mod's empty copies)
//   * updates plugins.txt (compiled plugins off, used dummies on, at the end)
//   * updates loadorder.txt (used dummies at the end)
//   * adds the compiled plugins' BA2s to sResourceArchiveList2 in Fallout4Custom.ini
//   * writes the persistent, versioned flag: setup_state.ini
//
// Backups of plugins.txt, loadorder.txt and Fallout4Custom.ini are kept in
// <Multiplexer>\Backup; RestoreSetup() undoes everything.
//
// On every launch the DLL checks the flag (CheckSetup) and does nothing
// unless setup is missing, its version is older than kSetupVersion, the mod
// list changed since, or the installed files were reverted (MO2 rewrites
// plugins.txt when it starts the game).
// ============================================================================

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "autoroute.hpp"
#include "compiler.hpp"

// Bump when a mod update needs every existing setup rebuilt (new record
// types, changed rules, changed output format). Setups made with an older
// version are redone automatically at the next launch.
constexpr int kSetupVersion = 1;

struct SetupPaths
{
    std::filesystem::path pluginsTxt;       // the plugins.txt the game reads
    std::filesystem::path loadorderTxt;     // next to it (MO2: the profile's)
    std::filesystem::path customIni;        // Fallout4Custom.ini the game reads
    std::filesystem::path baseIni;          // Fallout4.ini next to it
    std::filesystem::path pluginTargetDir;  // where compiled Dummy_*.esp go (Data, or MO2 overwrite)
    std::filesystem::path cccFile;          // Fallout4.ccc
};

struct SetupState
{
    int version = 0;
    bool completed = false;
    bool suspended = false;                 // undone with RestoreSetup: do not set up again by itself
    std::string method;                     // "CSV Builder" or "Runtime"
    std::string fingerprint;
    std::string timestamp;
    std::string toolVersion;
    std::vector<std::string> compiledPlugins;
    std::vector<std::string> installedDummies;
    std::vector<std::string> addedArchives;
    std::map<std::string, std::string> dummyHashes;   // dummy -> "size:hash" as installed
    bool archiveRecorded = false;
    bool archiveKeyWasPresent = false;
};

enum class SetupNeed { None, NotDone, VersionChanged, ModsChanged, InstallReverted, Suspended };
const char* SetupNeedText(SetupNeed need);

struct SetupCheck
{
    SetupNeed need = SetupNeed::NotDone;
    SetupState state;
    std::string detail;
};

struct SetupOutcome
{
    bool ok = false;                        // compiled (possibly nothing to compile)
    bool installed = false;                 // everything written to disk
    std::string error;
    CompileResult compile;
    AutoRouteSummary routing;
    std::filesystem::path servedPluginsTxt; // fallback when installing failed
};

std::filesystem::path SetupStateFile();
SetupState LoadSetupState();
bool SaveSetupState(const SetupState& state);

// Is a setup needed? verify=false trusts a completed, current-version flag
// without looking at the mod list (bVerifySetupOnLaunch=0).
SetupCheck CheckSetup(const SetupPaths& paths, bool verify = true);

// Run the whole setup. The caller has loaded the configuration (protected
// list, bAutoRoute) and pointed the core at the install (data roots, game
// root, Multiplexer folder).
SetupOutcome RunSetup(const SetupPaths& paths, const std::string& method, const std::string& toolVersion);

// Undo a setup: plugins re-enabled, dummies restored, archive list restored.
// Marks the state "suspended" so the runtime does not set up again until the
// user applies a setup with the CSV Builder (or deletes setup_state.ini).
std::string RestoreSetup(const SetupPaths& paths);

// Characters free in sResourceArchiveList2, not counting archives a previous
// setup added (so a preview after setup matches what a rebuild would do).
std::size_t SetupArchiveBudget(const SetupPaths& paths);

// plugins.txt after setup (exposed for tests).
std::string BuildSetupPluginsTxt(const std::string& current, const std::vector<std::string>& compiledNow,
                                 const std::vector<std::string>& previouslyCompiled,
                                 const std::vector<std::string>& usedDummies);
