#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

class TESForm;

// Plugin alias map (lower-case original plugin name -> dummy plugin name),
// loaded from slot.cfg [Aliases]. Defined in runtime_hooks.cpp.
extern std::unordered_map<std::string, std::string> g_pluginAliasMap;

// Install the LookupFormByID detour (and, if enabled, the alias hooks).
// Call this AFTER InitInjectionContext so the rewrite table is ready.
// Returns true if the FormID hook is active.
bool InitRuntimeHooks();

// Statistics (for diagnostics).
struct RuntimeHookStats
{
    std::uint64_t rewrites = 0;           // lookups that were redirected
    std::uint64_t fallbacks = 0;          // redirected lookup returned null -> used original ID
};
RuntimeHookStats GetRuntimeHookStats();

// One-line, user-facing description of the FormID hook state.
const std::string& GetRuntimeHookStatus();
