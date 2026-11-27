#include "pch.h"
#include "autoroute.hpp"

#include "config.hpp"
#include "diagnostics.h"
#include "identity.h"
#include "loadorder.hpp"
#include "log.hpp"
#include "scanner.hpp"
#include "utils.hpp"

#include <map>

namespace
{
    constexpr std::uint32_t kDummyCapacity = 0x00FFFFFFu - 0x000800u + 1; // local IDs 0x800..0xFFFFFF

    constexpr std::uint32_t fourcc(const char (&s)[5])
    {
        return std::uint32_t(std::uint8_t(s[0])) | (std::uint32_t(std::uint8_t(s[1])) << 8) |
               (std::uint32_t(std::uint8_t(s[2])) << 16) | (std::uint32_t(std::uint8_t(s[3])) << 24);
    }

    const char* PrimaryCategory(const ModuleDescriptor& m, bool includeOverrides)
    {
        bool weap = false, armo = false, kywd = false, lvli = false;
        for (const auto& r : m.records) {
            if (!r.isOwned && !includeOverrides)
                continue;
            if (r.type == fourcc("WEAP")) weap = true;
            else if (r.type == fourcc("ARMO")) armo = true;
            else if (r.type == fourcc("KYWD")) kywd = true;
            else if (r.type == fourcc("LVLI")) lvli = true;
        }
        if (weap) return "Weapons";
        if (armo) return "Armor";
        if (kywd) return "Keywords";
        if (lvli) return "LeveledLists";
        return nullptr;
    }

    std::size_t OwnedCount(const ModuleDescriptor& m)
    {
        return m.records.size() - m.overrideCount;
    }
}

const std::vector<DummySlotDef>& DummySlots()
{
    static const std::vector<DummySlotDef> slots = {
        { "Dummy_Weapons_01.esp",      1001, "Weapons" },
        { "Dummy_Weapons_02.esp",      1002, "Weapons" },
        { "Dummy_Weapons_03.esp",      1003, "Weapons" },
        { "Dummy_Weapons_04.esp",      1004, "Weapons" },
        { "Dummy_Weapons_05.esp",      1005, "Weapons" },
        { "Dummy_Armor_01.esp",        2001, "Armor" },
        { "Dummy_Armor_02.esp",        2002, "Armor" },
        { "Dummy_Armor_03.esp",        2003, "Armor" },
        { "Dummy_Armor_04.esp",        2004, "Armor" },
        { "Dummy_Armor_05.esp",        2005, "Armor" },
        { "Dummy_Keywords_01.esp",     3001, "Keywords" },
        { "Dummy_Keywords_02.esp",     3002, "Keywords" },
        { "Dummy_Keywords_03.esp",     3003, "Keywords" },
        { "Dummy_Keywords_04.esp",     3004, "Keywords" },
        { "Dummy_Keywords_05.esp",     3005, "Keywords" },
        { "Dummy_LeveledLists_01.esp", 4001, "LeveledLists" },
        { "Dummy_LeveledLists_02.esp", 4002, "LeveledLists" },
        { "Dummy_LeveledLists_03.esp", 4003, "LeveledLists" },
        { "Dummy_LeveledLists_04.esp", 4004, "LeveledLists" },
        { "Dummy_LeveledLists_05.esp", 4005, "LeveledLists" },
    };
    return slots;
}

bool IsDummyPlugin(const std::string& pluginName)
{
    for (const auto& d : DummySlots()) {
        if (iequals(pluginName, d.name))
            return true;
    }
    return false;
}

AutoRouteSummary BuildAutoRouting(SlotDescriptor& slot, std::vector<CSVSlot>& csvSlots, bool compileMode)
{
    AutoRouteSummary summary;
    const LoadOrder& lo = GetLoadOrder();

    slot.fileIndex = 0xF0; // unused by auto routing; kept for diagnostics
    slot.modules.clear();
    csvSlots.clear();

    // Active, full-plugin dummies per category, in definition order.
    struct DummyState { const DummySlotDef* def; std::uint32_t used; std::size_t csvIndex; };
    std::map<std::string, std::vector<DummyState>> dummiesByCategory;
    for (const auto& d : DummySlots()) {
        const LoadOrderEntry* e = lo.Find(d.name);
        bool isLight = e && e->isLight;
        if (!e) {
            if (!compileMode)
                continue;
            PluginHeaderInfo info;
            if (!read_plugin_header(find_plugin_path(d.name), info))
                continue;   // not installed
            isLight = info.IsLight(d.name);
        }
        if (isLight) {
            logf("AutoRoute: %s is ESL-flagged and cannot host records; ignored.", d.name);
            continue;
        }
        dummiesByCategory[d.category].push_back({ &d, 0, std::size_t(-1) });
        ++summary.activeDummies;
    }

    if (summary.activeDummies == 0)
        logf("AutoRoute: no dummy plugin is active in the load order - nothing can be routed.");

    for (const auto& e : lo.Entries())
    {
        if (e.isImplicit) {
            summary.kept.emplace_back(e.name, "base game, DLC or Creation Club");
            continue;
        }
        if (IsDummyPlugin(e.name)) {
            summary.kept.emplace_back(e.name, "dummy plugin");
            continue;
        }

        ++summary.considered;

        if (IsPluginProtected(e.name) || IsSystemDependentCall(e.name.c_str())) {
            ++summary.protectedOrSystem;
            summary.kept.emplace_back(e.name, IsPluginProtected(e.name) ? "protected (protected_plugins.json)"
                                                                         : "referenced by an F4SE DLL");
            continue; // never scanned: saves time on large lists
        }

        ModuleDescriptor m;
        m.name = e.name;
        if (!scan_plugin_metadata(e.name, m)) {
            summary.kept.emplace_back(e.name, "file not found or not a valid plugin");
            continue;
        }
        scan_plugin_records(e.name, m);

        if (m.containsWorldspace) {
            ++summary.worldspace;
            summary.kept.emplace_back(e.name, "contains worldspace records");
            // Keep it in the slot so SkippedModules.txt lists it; it has no route.
            m.records.clear();
            m.records.shrink_to_fit();
            slot.modules.push_back(std::move(m));
            continue;
        }

        const char* category = PrimaryCategory(m, false);
        if (!category && compileMode)
            category = PrimaryCategory(m, true);
        if (!category) {
            ++summary.nothingToMap;
            summary.kept.emplace_back(e.name, "no KYWD/ARMO/WEAP/LVLI records");
            continue;
        }

        const std::uint32_t needed = static_cast<std::uint32_t>(OwnedCount(m));
        // (override-only plugins need no new FormIDs: needed == 0)
        DummyState* target = nullptr;
        for (auto& ds : dummiesByCategory[category]) {
            if (kDummyCapacity - ds.used >= needed) {
                target = &ds;
                break;
            }
        }

        if (!target) {
            ++summary.noDummyAvailable;
            summary.kept.emplace_back(e.name, std::string("no ") + category + " dummy plugin installed");
            logf("AutoRoute: no active %s dummy plugin with room for '%s' (%u records).",
                category, e.name.c_str(), needed);
            continue;
        }

        target->used += needed;
        if (target->csvIndex == std::size_t(-1)) {
            CSVSlot cs;
            cs.dummyPlugin = target->def->name;
            cs.virtualID = target->def->virtualID;
            cs.category = target->def->category;
            target->csvIndex = csvSlots.size();
            csvSlots.push_back(std::move(cs));
        }
        csvSlots[target->csvIndex].sourceMods.push_back(e.name);

        if (g_debugLogging)
            logf("AutoRoute: %s (%s, %u new records) -> %s", e.name.c_str(), category, needed, target->def->name);

        ++summary.routed;
        slot.modules.push_back(std::move(m));
    }

    logf("AutoRoute: %zu plugins considered, %zu routed into %zu dummy plugins "
         "(%zu worldspace, %zu protected/system, %zu with nothing to map, %zu without a free dummy).",
        summary.considered, summary.routed, csvSlots.size(),
        summary.worldspace, summary.protectedOrSystem, summary.nothingToMap, summary.noDummyAvailable);

    Diagnostics_RecordEvent(DiagnosticsEventType::Info,
        "AutoRoute: " + std::to_string(summary.routed) + " plugins routed into " +
        std::to_string(csvSlots.size()) + " dummy plugins");

    return summary;
}
