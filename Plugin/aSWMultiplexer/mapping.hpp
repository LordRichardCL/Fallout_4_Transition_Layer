#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "records.hpp"

// Represents one original module (plugin) that will be multiplexed into a dummy slot.
struct ModuleDescriptor
{
    std::string name;                                  // Module name (e.g., "MyWeapons.esp")
    std::vector<std::string> ba2Paths;                 // Paths to BA2 archives belonging to this module

    // Maps local form IDs (from the source module) to composed target FormIDs in the dummy slot.
    std::unordered_map<std::uint32_t, std::uint32_t> formIdMap;

    // --- Plugin header (filled by scan_plugin_metadata) ---
    bool headerScanned = false;
    bool isESL = false;                                // light plugin (ESL flag or .esl extension)
    bool isMaster = false;                             // ESM flag or .esm/.esl extension
    std::uint32_t headerFlags = 0;                     // TES4 flags (0x80 = localized)
    std::vector<std::string> masters;                  // MAST list, in file order

    // --- Runtime load order (filled from the load order resolver) ---
    bool isActive = false;                             // present in the active load order
    std::uint8_t  originalFileIndex = 0xFF;            // runtime index for full plugins
    std::uint16_t eslSlot = 0;                         // runtime FE-slot (0x000-0xFFF) for light plugins

    // --- Routing (filled from the CSV) ---
    std::string   dummyPlugin;                         // CSV DummySlot assigned to this module
    std::uint8_t  targetFileIndex = 0xFF;              // runtime index of dummyPlugin

    // --- Exclusions ---
    bool containsWorldspace = false;                   // WRLD/CELL content detected
    bool isProtected = false;                          // listed in protected_plugins.json
    bool isSystemDependent = false;                    // referenced by an F4SE DLL

    // --- Record cache (filled once by scan_plugin_records) ---
    bool recordsScanned = false;
    std::vector<RawRecord> records;
    std::size_t overrideCount = 0;                     // records that override master forms
    std::size_t compressedCount = 0;
    std::vector<std::uint32_t> otherGroups;            // non-empty top-level groups other than KYWD/WEAP/ARMO/LVLI/WRLD/CELL

    // Runtime FormID of a record owned by this module.
    std::uint32_t RuntimeFormID(std::uint32_t localFormID) const
    {
        if (isESL)
            return 0xFE000000u | (std::uint32_t(eslSlot & 0x0FFFu) << 12) | (localFormID & 0x0FFFu);
        return (std::uint32_t(originalFileIndex) << 24) | (localFormID & 0x00FFFFFFu);
    }

    // True if this module should take part in FormID rewriting.
    bool IsMultiplexable() const
    {
        return isActive && !containsWorldspace && !isProtected && !isSystemDependent &&
               targetFileIndex != 0xFF;
    }
};

// Represents one dummy file index where multiple modules are multiplexed.
struct SlotDescriptor
{
    std::uint8_t fileIndex = 0;                        // Fallback dummy file index from slot.cfg
    std::vector<ModuleDescriptor> modules;             // Modules multiplexed into this slot
};

// Load slot configuration from disk.
bool load_slot_config(SlotDescriptor& outSlot);

// Utility: trim whitespace from a string and return a new copy.
std::string trim_copy(const std::string& s);
