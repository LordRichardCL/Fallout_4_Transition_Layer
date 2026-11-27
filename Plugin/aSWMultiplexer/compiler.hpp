#pragma once

// ============================================================================
// Launch-time compiler
//
// The runtime alternative to Multiplexer Renewed's offline compiler. At every
// launch (cached when nothing changed) the routed plugins' records are
// compiled into the Dummy_*.esp plugins; the game is then served:
//   * the compiled dummy plugins instead of the empty ones in Data\,
//   * a plugins.txt where the compiled plugins are switched off and the
//     compiled dummies are switched on at the end of the load order,
//   * an archive list that still loads the compiled plugins' BA2s.
// Original mod files are never modified (Renewed ground rule 4).
//
// A plugin is compiled only when the result provably reproduces it:
//   - its only non-empty groups are KYWD / ARMO / WEAP / LVLI;
//   - every subrecord is known (FormID positions from the Renewed record
//     definitions) and no record carries scripts (VMAD) or owner data (COED);
//   - it is not localized (its strings would live in files named after it);
//   - no MCM config names it;
//   - no plugin that stays in the load order uses it as a master
//     (a plugin cannot load without its masters - ground rule 2);
//   - moving its overrides to the end of the load order changes no winner;
//   - its archives fit in the game's 1,023-character archive list.
// Everything else stays in the load order, with the reason recorded.
// ============================================================================

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "csv_loader.hpp"
#include "mapping.hpp"

struct CompileOptions
{
    // Characters still free in sResourceArchiveList2 (1,023 - current length).
    std::size_t archiveBudget = 0;

    // Plan only: decide what would be compiled, write nothing (CSV Builder preview).
    bool dryRun = false;
};

struct CompilePlanEntry
{
    std::string plugin;
    std::string dummy;
    bool compiled = false;
    std::string reason;                 // why it stays (empty when compiled)
    std::size_t newRecords = 0;
    std::size_t overrides = 0;
    std::vector<std::string> archives;
};

struct CompiledOutput
{
    std::string dummy;
    std::filesystem::path file;
    std::size_t records = 0;
    std::vector<std::string> masters;
    std::vector<std::string> sources;
};

struct CompileResult
{
    bool ok = false;
    bool fromCache = false;
    std::string error;
    std::vector<CompilePlanEntry> plan;
    std::vector<CompiledOutput> outputs;
    std::vector<std::string> compiledPlugins;   // switched off in the served plugins.txt
    std::vector<std::string> archives;          // appended to sResourceArchiveList2
    std::filesystem::path pluginsTxt;           // served instead of the real one
};

// Static checks that need only the plugin itself (also used by the CSV
// Builder to explain its preview). Returns an empty string when eligible.
std::string CheckCompileEligibility(const ModuleDescriptor& module);

// Compile the routed modules of 'slot' (records must be scanned) into the
// dummy plugins named in 'routes'. Writes outputs, plugins.txt, FormMap.tsv,
// manifest and fingerprint under <Multiplexer>\\Compiled.
CompileResult CompileRoutedPlugins(SlotDescriptor& slot, const std::vector<CSVSlot>& routes, const CompileOptions& options);

// Fingerprint of everything that influences the compiled result (active
// plugins with size + date, dummy plugins, F4SE DLLs, protected list, version).
std::string ComputeCompileFingerprint();

// Re-use the previous build if its fingerprint matches. Fills 'result' from
// the saved manifest.
bool LoadCachedCompile(const std::string& fingerprint, CompileResult& result);
void SaveCompileFingerprint(const std::string& fingerprint, const CompileResult& result);

std::filesystem::path CompiledDir();
