#include "pch.h"

#include "injector.hpp"
#include "scanner.hpp"
#include "mapping.hpp"
#include "log.hpp"
#include "csv_loader.hpp"
#include "config.hpp"
#include "records.hpp"
#include "diagnostics.h"
#include "identity.h"
#include "loadorder.hpp"
#include "utils.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>

// ============================================================================
// Runtime rewrite table
//
// Built once at startup, then published through an atomic pointer and never
// modified again, so the LookupFormByID hook can read it from any thread
// without locks. The old implementation linearly scanned every module on
// every lookup, wrote to an unsynchronised static std::unordered_set from the
// hook, and kept a pointer to a SlotDescriptor that lived on the stack of
// F4SEPlugin_Load (dangling as soon as Load returned).
// ============================================================================

namespace
{
    struct RewriteTable
    {
        std::unordered_map<std::uint32_t, std::uint32_t> map; // runtime source FormID -> target FormID
    };

    std::atomic<const RewriteTable*> g_rewriteTable{ nullptr };
    InjectionContext g_injectionContext;

    // FormIDs below 0x800 are reserved by the engine in every plugin.
    constexpr std::uint32_t kFirstAllocatableLocalID = 0x000800u;
    constexpr std::uint32_t kLastAllocatableLocalID = 0x00FFFFFFu;

    std::string to_hex(std::uint32_t value)
    {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%08X", value);
        return buf;
    }

    std::uint32_t LocalKey(const ModuleDescriptor& m, const RawRecord& r)
    {
        return m.isESL ? (r.localFormID & 0x00000FFFu) : (r.localFormID & 0x00FFFFFFu);
    }

    // Translate a file-relative reference from module 'm' to a runtime FormID,
    // then through the rewrite table. Returns 0 if it cannot be resolved.
    std::uint32_t remap_reference(const ModuleDescriptor& m, std::uint32_t fileFormID)
    {
        const LoadOrderEntry* self = GetLoadOrder().Find(m.name);
        if (!self)
            return 0;

        const std::uint32_t runtimeID = GetLoadOrder().FileToRuntimeFormID(*self, fileFormID);
        if (!runtimeID)
            return 0;

        return ResolveAndRewriteFormID(runtimeID);
    }

    bool inject_single_record_stub(const ModuleDescriptor& m, const RawRecord& r, std::uint32_t targetFormID)
    {
        if (g_debugLogging) {
            logf("Stub inject: module=%s, type=%.4s, source=%08X, target=%08X, editorID=%s",
                m.name.c_str(),
                reinterpret_cast<const char*>(&r.type),
                m.RuntimeFormID(r.localFormID),
                targetFormID,
                r.payload.editorName.c_str());
        }

        for (const auto& entry : r.payload.lvliEntries) {
            const std::uint32_t remapped = remap_reference(m, entry.formID);
            if (remapped != 0) {
                Diagnostics_RecordPluginLVLIRemap(m.name);
                if (g_eslDebug) {
                    logf("  LVLI entry (%s): file %08X -> runtime %08X",
                        m.isESL ? "ESL" : "STD", entry.formID, remapped);
                }
            }
        }

        return true;
    }
}

// ============================================================================
// Context / rewrite
// ============================================================================

void InitInjectionContext(
    const SlotDescriptor& slot,
    const std::vector<ModuleDescriptor>& modules)
{
    g_injectionContext.slot = &slot;
    g_injectionContext.modules = &modules;

    auto* table = new RewriteTable();
    for (const auto& m : modules) {
        if (!m.IsMultiplexable())
            continue;

        for (const auto& kv : m.formIdMap) {
            const std::uint32_t source = m.RuntimeFormID(kv.first);
            auto ins = table->map.emplace(source, kv.second);
            if (!ins.second) {
                Diagnostics_RecordMappingIssue("Duplicate runtime source FormID " + to_hex(source) +
                    " (module " + m.name + ")");
            }
        }
    }

    // Publish. Any previous table is intentionally leaked: another thread may
    // still be reading it, and this only happens once per session.
    g_rewriteTable.store(table, std::memory_order_release);

    logf("Injection subsystem initialized: %zu modules, %zu FormIDs in rewrite table.",
        modules.size(), table->map.size());
}

std::size_t GetRewriteTableSize()
{
    const RewriteTable* t = g_rewriteTable.load(std::memory_order_acquire);
    return t ? t->map.size() : 0;
}

std::string ExplainFormIDRewrite(uint32_t originalFormID, uint32_t rewrittenFormID)
{
    if (originalFormID == rewrittenFormID)
        return "FormID was not rewritten (no mapping applied).";

    return "FormID was rewritten from " + to_hex(originalFormID) + " to " +
        to_hex(rewrittenFormID) +
        " based on module formIdMap mapping into the dummy slot.";
}

uint32_t ResolveAndRewriteFormID(uint32_t formID)
{
    if (!g_enableRuntimeRewrite)
        return formID;

    const RewriteTable* t = g_rewriteTable.load(std::memory_order_acquire);
    if (!t)
        return formID;

    auto it = t->map.find(formID);
    return it == t->map.end() ? formID : it->second;
}

// ============================================================================
// Preparation
// ============================================================================

void prepare_modules(SlotDescriptor& slot, const std::vector<CSVSlot>& csvSlots)
{
    const LoadOrder& lo = GetLoadOrder();

    for (auto& m : slot.modules) {
        if (!m.headerScanned && !scan_plugin_metadata(m.name, m)) {
            logf("WARNING: '%s' not found in Data or has an invalid header.", m.name.c_str());
            Diagnostics_RecordPluginSkip(m.name);
            continue;
        }

        m.isProtected = IsPluginProtected(m.name);
        m.isSystemDependent = IsSystemDependentCall(m.name.c_str());

        if (const LoadOrderEntry* e = lo.Find(m.name)) {
            m.isActive = true;
            if (e->isLight != m.isESL) {
                logf("WARNING: light-flag mismatch for '%s' (header=%d, load order=%d).",
                    m.name.c_str(), m.isESL, e->isLight);
            }
            m.isESL = e->isLight;
            m.originalFileIndex = e->isLight ? 0xFF : e->fileIndex;
            m.eslSlot = e->isLight ? e->lightIndex : 0;
        }
        else {
            m.isActive = false;
        }

        // Routing: which dummy plugin does this module go to?
        if (const CSVSlot* cs = find_csv_slot_for_plugin(csvSlots, m.name)) {
            m.dummyPlugin = cs->dummyPlugin;
            const LoadOrderEntry* d = lo.Find(cs->dummyPlugin);
            if (!d) {
                logf("WARNING: dummy plugin '%s' (for '%s') is not active in the load order.",
                    cs->dummyPlugin.c_str(), m.name.c_str());
            }
            else if (d->isLight) {
                logf("WARNING: dummy plugin '%s' is ESL-flagged; dummy plugins must be full ESPs.",
                    cs->dummyPlugin.c_str());
            }
            else {
                m.targetFileIndex = d->fileIndex;
            }
        }

        const char* reason = nullptr;
        if (!m.isActive)               reason = "not active in load order";
        else if (m.containsWorldspace) reason = "contains worldspace records";
        else if (m.isProtected)        reason = "protected (protected_plugins.json)";
        else if (m.isSystemDependent)  reason = "referenced by an F4SE DLL";
        else if (m.dummyPlugin.empty()) reason = "not listed in the CSV";
        else if (m.targetFileIndex == 0xFF) reason = "dummy plugin unavailable";

        if (reason) {
            logf("Module '%s': excluded from multiplexing (%s).", m.name.c_str(), reason);
            Diagnostics_RecordEvent(DiagnosticsEventType::Info, "Excluded " + m.name + ": " + reason);
        }
        else if (g_eslDebug || g_debugLogging) {
            if (m.isESL)
                logf("Module '%s': light, FE:%03X -> %s (%02X)", m.name.c_str(), m.eslSlot,
                    m.dummyPlugin.c_str(), m.targetFileIndex);
            else
                logf("Module '%s': index %02X -> %s (%02X)", m.name.c_str(), m.originalFileIndex,
                    m.dummyPlugin.c_str(), m.targetFileIndex);
        }
    }
}

// Mount BA2 archives
bool mount_archives(SlotDescriptor& slot)
{
    for (auto& m : slot.modules) {
        if (m.ba2Paths.empty())
            m.ba2Paths = discover_ba2s(m.name);
        for (const auto& p : m.ba2Paths)
            logf("Mount BA2 (stub, no actual mount): %s", p.c_str());
    }
    return true;
}

// ============================================================================
// Form maps
//
// Old behaviour: target = (slot.fileIndex << 24) | (0x100 + 0x400*n + localID).
// With full-plugin local IDs up to 0xFFFFFF this overlapped between modules
// and overflowed into the plugin byte. inject_records() meanwhile composed
// (virtualID << 24) where virtualID is 1001..4005, which overflows 32 bits.
// The two halves therefore disagreed about every target FormID.
//
// New behaviour: each owned record is allocated the next free local ID in
// its CSV dummy plugin (starting at 0x800). Allocation order is the slot.cfg
// module order followed by file order, so it is deterministic for a given
// configuration. Overrides of master records are never remapped.
// ============================================================================

bool build_form_maps(SlotDescriptor& slot)
{
    std::map<std::uint8_t, std::uint32_t> nextLocal; // per target dummy plugin
    std::size_t total = 0;

    log_progress("Building form maps", 0, (int)slot.modules.size());

    for (std::size_t mi = 0; mi < slot.modules.size(); ++mi)
    {
        ModuleDescriptor& m = slot.modules[mi];
        m.formIdMap.clear();

        if (!m.isActive || m.targetFileIndex == 0xFF || m.isProtected || m.isSystemDependent) {
            log_progress("Building form maps", (int)(mi + 1), (int)slot.modules.size());
            continue;
        }

        const std::vector<RawRecord>& recs = scan_plugin_records(m.name, m);

        if (m.containsWorldspace) {
            logf("Skipping form map build for '%s' (contains worldspace records).", m.name.c_str());
            Diagnostics_RecordPluginSkip(m.name);
            log_progress("Building form maps", (int)(mi + 1), (int)slot.modules.size());
            continue;
        }

        std::uint32_t& next = nextLocal.emplace(m.targetFileIndex, kFirstAllocatableLocalID).first->second;

        for (const RawRecord& r : recs)
        {
            Diagnostics_RecordPluginScan(m.name);

            if (!r.isOwned)
                continue; // override of a master record: leave it alone

            const std::uint32_t localKey = LocalKey(m, r);
            if (m.formIdMap.count(localKey)) {
                Diagnostics_RecordMappingIssue("Duplicate local key " + to_hex(localKey) + " in " + m.name);
                continue;
            }

            if (next > kLastAllocatableLocalID) {
                Diagnostics_RecordMappingIssue("Dummy plugin " + m.dummyPlugin + " is full; " +
                    m.name + " only partially mapped.");
                logf("ERROR: dummy plugin '%s' has run out of FormIDs.", m.dummyPlugin.c_str());
                break;
            }

            const std::uint32_t target = (std::uint32_t(m.targetFileIndex) << 24) | next++;
            m.formIdMap.emplace(localKey, target);

            if (g_eslDebug) {
                Diagnostics_RecordFormIDTrace(m.name, m.RuntimeFormID(localKey), localKey, target,
                    m.isESL, m.dummyPlugin, "owned record mapped into dummy plugin");
            }
        }

        total += m.formIdMap.size();
        logf("Form map built for %s: %zu entries (%zu overrides left untouched)",
            m.name.c_str(), m.formIdMap.size(), m.overrideCount);
        log_progress("Building form maps", (int)(mi + 1), (int)slot.modules.size());
    }

    logf("Form maps complete: %zu FormIDs mapped across %zu dummy plugins.", total, nextLocal.size());
    return true;
}

// ============================================================================
// Inject records (stub)
// ============================================================================

bool inject_records(
    const SlotDescriptor& slot,
    const std::vector<CSVSlot>& csvSlots)
{
    (void)csvSlots; // routing was resolved in prepare_modules()

    log_progress("Injecting modules", 0, (int)slot.modules.size());

    for (std::size_t mi = 0; mi < slot.modules.size(); ++mi)
    {
        const ModuleDescriptor& m = slot.modules[mi];

        if (!m.IsMultiplexable() || m.formIdMap.empty()) {
            log_progress("Injecting modules", (int)(mi + 1), (int)slot.modules.size());
            continue;
        }

        std::size_t injected = 0;
        for (const RawRecord& r : m.records)
        {
            if (!r.isOwned)
                continue;

            auto it = m.formIdMap.find(LocalKey(m, r));
            if (it == m.formIdMap.end())
                continue;

            if (inject_single_record_stub(m, r, it->second)) {
                ++injected;
                Diagnostics_RecordPluginInjection(m.name);
            }
        }

        logf("Stub-injected %zu forms for %s -> %s", injected, m.name.c_str(), m.dummyPlugin.c_str());
        log_progress("Injecting modules", (int)(mi + 1), (int)slot.modules.size());
    }

    // SkippedModules.txt
    if (g_writeSkippedModules)
    {
        const std::string outPath = MultiplexerFile("SkippedModules.txt").string();
        std::ofstream out(outPath, std::ios::out | std::ios::trunc);

        if (out.is_open())
        {
            out << "=== Multiplexer: Skipped Modules (Worldspace Detected) ===\n\n";

            bool any = false;
            for (const auto& m : slot.modules)
            {
                if (m.containsWorldspace)
                {
                    any = true;
                    out << m.name << "\n";
                }
            }

            if (!any)
                out << "(none)\n";

            out.close();
            logf("SkippedModules.txt written (%s)", any ? "entries present" : "no skipped modules");
        }
        else
        {
            logf("ERROR: Could not write SkippedModules.txt");
        }
    }

    return true;
}
