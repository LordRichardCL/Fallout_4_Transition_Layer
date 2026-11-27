#pragma once

// ============================================================================
// Record definitions: which record types the launch-time compiler can
// compile, and where their FormIDs are.
//
// Ported from Fallout 4 Multiplexer Renewed's RecordDefinitions (Fallout 4
// 1.10.163, form version 131; layouts from xEdit's wbDefinitionsFO4.pas and
// confirmed by Renewed's definition check on real load orders), limited to
// top-level record types without child groups and without the special
// decoders this framework does not carry (scripts, perks, packages,
// navmeshes, dialogue, furniture markers, sound descriptor data).
//
// A subrecord that is not described makes its plugin ineligible: nothing is
// ever copied with a reference that might not be rewritten.
// ============================================================================

#include <cstdint>
#include <string>
#include <vector>

namespace recdefs
{
    // True if records of this type can be compiled (and are scanned).
    bool IsSupportedType(std::uint32_t sig);

    // All supported types (for documentation / tests).
    const std::vector<std::uint32_t>& SupportedTypes();

    // Position of a top-level group in Fallout4.esm's canonical group order.
    int GroupRank(std::uint32_t sig);

    // Byte offsets (within the record data) of every FormID. Returns an empty
    // string on success, otherwise why the record cannot be compiled.
    std::string CollectFormIDSlots(std::uint32_t type, const std::vector<std::uint8_t>& data, std::vector<std::uint32_t>& slots);

    // Display category of a record type: Weapons, Armor, Keywords,
    // LeveledLists, Crafting, Consumables, Effects, World, Other.
    const char* CategoryOf(std::uint32_t sig);
}
