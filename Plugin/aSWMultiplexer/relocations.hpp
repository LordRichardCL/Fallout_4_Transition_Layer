#pragma once

#include <cstdint>

#include "F4SE_Types.h"

// ============================================================================
// Function pointer types
// ============================================================================

class TESForm;

// TESForm* LookupFormByID(UInt32 formID)  -- matches F4SE's _LookupFormByID.
using LookupFormByID_t = TESForm* (*)(std::uint32_t formID);

// NOTE on the two alias hooks:
// In F4SE, DataHandler::LookupModByName / GetLoadedModIndex are *inline C++
// member functions* compiled into each F4SE plugin that uses them; they are
// not functions inside Fallout4.exe. There is therefore no game address to
// hook for them, and the signatures below (free functions, no 'this') do not
// match a member function either. The previous hard-coded addresses
// (0x003C2F30 / 0x003C2F70) patched arbitrary game code.
// They are kept only for a user who has located a real engine function with
// this exact signature; they are disabled unless bEnableAliasHooks=1 and an
// address is supplied in multiplexer.ini.
using LookupModByName_t = void* (*)(const char* name);
using GetLoadedModIndex_t = UInt8 (*)(const char* name);

// ============================================================================
// Addresses (Fallout4.exe 1.10.163, Old-Gen)
// ============================================================================
//
// Every value here is an RVA (offset from the Fallout4.exe image base).
//
// kLookupFormByID_RVA must be the offset F4SE itself uses for LookupFormByID.
// Copy it from your F4SE source tree:
//
//     extern\F4SE\f4se\GameForms.cpp
//         RelocAddr <_LookupFormByID> LookupFormByID(0x????????);
//
// The previous value (0x003C2F90) was a placeholder that sat 0x20 bytes after
// another placeholder and does not point at the function start. Patching the
// middle of a function corrupts it, so the default is now 0 (hook disabled)
// until a verified value is set here or in multiplexer.ini
// ([Hooks] uLookupFormByIDRVA=0x...). The detour engine additionally refuses
// to patch code it cannot safely relocate.
//
// ============================================================================

namespace Reloc
{
    constexpr std::uintptr_t kLookupFormByID_RVA = 0x00000000;
}
