#pragma once

#include <cstdint>
#include <string>
#include <vector>

// ============================================================================
// Record payload: parsed subrecord data (LVLI, keywords, etc.)
// ============================================================================

struct RecordPayload
{
    struct LvliEntry
    {
        // FormID as stored in the plugin file, i.e. the high byte is an index
        // into the plugin's own master list (NOT a runtime load-order index).
        std::uint32_t formID = 0;
        std::uint16_t level = 0;
        std::int16_t  count = 0;
        std::uint8_t  chanceNone = 0;
    };

    // EDID (editor ID), if present.
    std::string editorName;

    // LVLI entries parsed from LVLO subrecords
    std::vector<LvliEntry> lvliEntries;

    // Keyword FormIDs parsed from KWDA subrecords (file-relative FormIDs)
    std::vector<std::uint32_t> keywordFormIDs;
};

// ============================================================================
// RawRecord: one record from a plugin (KYWD/WEAP/ARMO/LVLI)
// ============================================================================

struct RawRecord
{
    // FormID exactly as stored in the plugin file (master-relative high byte).
    std::uint32_t fileFormID = 0;

    // Local FormID (0x00FFFFFF portion only)
    std::uint32_t localFormID = 0;

    // Record type (fourCC: 'KYWD','WEAP','ARMO','LVLI', etc.)
    std::uint32_t type = 0;

    // Record header flags
    std::uint32_t flags = 0;

    // True if this record is a NEW form owned by the plugin (high byte of the
    // file FormID == number of masters). False means it overrides a record
    // that belongs to one of the plugin's masters, which must never be
    // remapped into a dummy slot.
    bool isOwned = false;

    // True if the record data was zlib-compressed on disk.
    bool wasCompressed = false;

    // Header fields kept verbatim for the compiler.
    std::uint32_t vcInfo = 0;
    std::uint16_t formVersion = 0;
    std::uint16_t unknown = 0;

    // Subrecord bytes (decompressed). Used by the launch-time compiler.
    std::vector<std::uint8_t> data;

    bool IsDeleted() const { return (flags & 0x00000020u) != 0; }

    // Parsed payload (subrecords)
    RecordPayload payload;
};
