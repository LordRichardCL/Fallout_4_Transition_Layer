#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "csv_loader.hpp"
#include "mapping.hpp"

// ============================================================================
// Automatic routing (runtime replacement for csvbuilder.exe)
//
// With bAutoRoute=1 (default) the plugin decides at every launch which
// plugins go into which dummy ESP, from the live load order. The user no
// longer runs csvbuilder.exe or keeps a CSV / slot.cfg in sync with their
// mod list: install the DLL + dummy ESPs and the plugin does the rest.
//
// Rules (csvbuilder's routing + the eligibility lessons from Multiplexer
// Renewed):
//   * never base game, DLC or Creation Club content (implicit plugins);
//   * never the dummy plugins themselves;
//   * never protected (protected_plugins.json) or F4SE-DLL-referenced plugins;
//   * never plugins with worldspace content (WRLD/CELL groups);
//   * only plugins that ADD at least one WEAP/ARMO/KYWD/LVLI record; plugins
//     that only override records have nothing to multiplex;
//   * primary category: Weapons > Armor > Keywords > LeveledLists;
//   * each plugin goes to the first ACTIVE dummy of its category with room
//     for its records (in load order), so the result is deterministic.
// ============================================================================

struct DummySlotDef
{
    const char* name;
    std::uint32_t virtualID;
    const char* category;
};

// The 20 dummy plugins shipped with the mod (same table as csvbuilder).
const std::vector<DummySlotDef>& DummySlots();

bool IsDummyPlugin(const std::string& pluginName);

struct AutoRouteSummary
{
    std::size_t considered = 0;     // non-implicit, non-dummy active plugins
    std::size_t routed = 0;
    std::size_t worldspace = 0;
    std::size_t protectedOrSystem = 0;
    std::size_t nothingToMap = 0;
    std::size_t noDummyAvailable = 0;
    std::size_t activeDummies = 0;

    // Every active plugin that was not routed, with the reason (for the CSV Builder).
    std::vector<std::pair<std::string, std::string>> kept;

    // Main kind of content per plugin (lower-case name -> Weapons, Armor, ...).
    std::map<std::string, std::string> categories;
};

// Previous setup's assignments (lower-case plugin -> dummy). A plugin that
// was compiled before goes back into the same dummy so its compiled FormIDs
// (FormMap.tsv) stay the same - saves depend on them.
using DummyAssignments = std::map<std::string, std::string>;

// Dummy plugins in the order they load once compiled (pool order).
int DummyLoadRank(const std::string& dummy);

// Fill 'slot.modules' and 'csvSlots' from the resolved load order
// (GetLoadOrder() must have been built). Modules keep their scanned records,
// so the later pipeline does not parse any plugin twice.
//
// compileMode (launch-time compiler):
//   * the plugin enables the dummies it fills itself (served plugins.txt), so
//     a dummy only has to be installed in Data (redirect mode: enabled);
//   * plugins that only override records (e.g. leveled-list injections) are
//     routed too, since compiling them frees their load-order slot.
// compileMode packing: the dummies form one pool, filled in load-rank order
// until a dummy's FormID space or master limit (254) is reached - usually a
// single dummy holds everything, so every compiled full plugin frees a slot.
// Light (ESL) plugins are left alone unless bCompileLightPlugins=1: they use
// no full slot, so compiling them adds risk without benefit.
AutoRouteSummary BuildAutoRouting(SlotDescriptor& slot, std::vector<CSVSlot>& csvSlots,
                                  bool compileMode = false, const DummyAssignments* previous = nullptr);
