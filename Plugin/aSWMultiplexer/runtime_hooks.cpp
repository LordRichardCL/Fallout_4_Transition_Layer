#include "pch.h"

#include "runtime_hooks.hpp"
#include "config.hpp"
#include "detour.hpp"
#include "diagnostics.h"
#include "identity.h"
#include "injector.hpp"
#include "log.hpp"
#include "relocations.hpp"
#include "utils.hpp"

#include <atomic>

std::unordered_map<std::string, std::string> g_pluginAliasMap;

namespace
{
    LookupFormByID_t    s_originalLookupFormByID = nullptr;
    LookupModByName_t   s_originalLookupModByName = nullptr;
    GetLoadedModIndex_t s_originalGetLoadedModIndex = nullptr;

    std::atomic<std::uint64_t> s_rewrites{ 0 };
    std::atomic<std::uint64_t> s_fallbacks{ 0 };
    std::string s_status = "not initialised";

    // ------------------------------------------------------------------------
    // LookupFormByID
    //
    // Hot path: called many thousands of times per second from several
    // threads. No allocation, no locks, no logging unless ESL debug is on.
    //
    // Safety: the dummy plugins are empty until real injection exists, so a
    // rewritten ID may not resolve. In that case fall back to the original ID
    // instead of returning null (the old hook turned every mapped form into
    // "not found", breaking any mod that looked it up).
    // ------------------------------------------------------------------------
    TESForm* Hook_LookupFormByID(std::uint32_t formID)
    {
        const std::uint32_t rewritten = ResolveAndRewriteFormID(formID);

        if (rewritten != formID) {
            if (TESForm* form = s_originalLookupFormByID(rewritten)) {
                s_rewrites.fetch_add(1, std::memory_order_relaxed);
                if (g_eslDebug)
                    logf("Hook_LookupFormByID: %08X -> %08X", formID, rewritten);
                return form;
            }
            s_fallbacks.fetch_add(1, std::memory_order_relaxed);
        }

        return s_originalLookupFormByID(formID);
    }

    // ------------------------------------------------------------------------
    // Alias hooks (disabled by default, see relocations.hpp)
    // ------------------------------------------------------------------------
    const char* ResolvePluginAlias(const char* name)
    {
        if (!name)
            return nullptr;

        auto it = g_pluginAliasMap.find(to_lower(name));
        if (it == g_pluginAliasMap.end())
            return name;

        if (g_debugLogging)
            logf("Alias: '%s' -> '%s'", name, it->second.c_str());

        return it->second.c_str(); // map is immutable after startup
    }

    void* Hook_LookupModByName(const char* name)
    {
        if (IsSystemDependentCall(name))
            return s_originalLookupModByName(name);
        return s_originalLookupModByName(ResolvePluginAlias(name));
    }

    UInt8 Hook_GetLoadedModIndex(const char* name)
    {
        if (IsSystemDependentCall(name))
            return s_originalGetLoadedModIndex(name);
        return s_originalGetLoadedModIndex(ResolvePluginAlias(name));
    }
}

const std::string& GetRuntimeHookStatus()
{
    return s_status;
}

RuntimeHookStats GetRuntimeHookStats()
{
    RuntimeHookStats s;
    s.rewrites = s_rewrites.load(std::memory_order_relaxed);
    s.fallbacks = s_fallbacks.load(std::memory_order_relaxed);
    return s;
}

bool InitRuntimeHooks()
{
    const std::uintptr_t base = Detour::ModuleBase();
    bool formHookActive = false;

    // --- LookupFormByID ------------------------------------------------------
    if (!g_enableRuntimeRewrite) {
        s_status = "OFF: bEnableRuntimeRewrite=0 in multiplexer.ini";
        logf("InitRuntimeHooks: bEnableRuntimeRewrite=0 - FormID hook not installed.");
    }
    else if (GetRewriteTableSize() == 0) {
        s_status = "NOT NEEDED: no plugin was routed into a dummy plugin";
        logf("InitRuntimeHooks: rewrite table is empty - FormID hook not needed, not installed.");
    }
    else if (g_lookupFormByIDRVA == 0) {
        s_status = "OFF: [Hooks] uLookupFormByIDRVA is not set in multiplexer.ini";
        logf("InitRuntimeHooks: LookupFormByID RVA is not configured - FormID hook not installed. "
             "Set [Hooks] uLookupFormByIDRVA in multiplexer.ini (see relocations.hpp).");
        Diagnostics_RecordEvent(DiagnosticsEventType::Warning,
            "LookupFormByID RVA not configured; runtime rewrite inactive.");
    }
    else {
        void* original = Detour::Install(base + g_lookupFormByIDRVA,
            reinterpret_cast<const void*>(&Hook_LookupFormByID), "LookupFormByID");
        if (original) {
            s_originalLookupFormByID = reinterpret_cast<LookupFormByID_t>(original);
            formHookActive = true;
            s_status = "ACTIVE";
            Diagnostics_RecordEvent(DiagnosticsEventType::Info, "LookupFormByID hook installed.");
        }
        else {
            s_status = "FAILED: the address did not pass the safety checks (see Multiplexer.log)";
            Diagnostics_RecordEvent(DiagnosticsEventType::Error,
                "LookupFormByID hook NOT installed (see Multiplexer.log).");
        }
    }

    // --- Alias hooks --------------------------------------------------------
    if (g_enableAliasHooks) {
        if (g_lookupModByNameRVA == 0 || g_getLoadedModIndexRVA == 0) {
            logf("InitRuntimeHooks: bEnableAliasHooks=1 but alias hook RVAs are not set - skipped.");
        }
        else {
            void* a = Detour::Install(base + g_lookupModByNameRVA,
                reinterpret_cast<const void*>(&Hook_LookupModByName), "LookupModByName");
            if (a)
                s_originalLookupModByName = reinterpret_cast<LookupModByName_t>(a);

            void* b = Detour::Install(base + g_getLoadedModIndexRVA,
                reinterpret_cast<const void*>(&Hook_GetLoadedModIndex), "GetLoadedModIndex");
            if (b)
                s_originalGetLoadedModIndex = reinterpret_cast<GetLoadedModIndex_t>(b);
        }
    }

    return formHookActive;
}
