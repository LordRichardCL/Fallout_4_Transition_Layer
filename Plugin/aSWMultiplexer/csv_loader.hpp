#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Represents one dummy slot row from the CSV written by csvbuilder.exe:
//
//   "DummySlot","Virtual_ID","Category","Mods"
//   "Dummy_Weapons_01.esp","1001","Weapons","A.esp, B.esp"
//
// virtualID is a logical slot number (1001..4005). It is NOT a load-order
// index and must never be shifted into the high byte of a FormID; the
// runtime index of dummyPlugin comes from the load order resolver.
struct CSVSlot {
    std::string dummyPlugin;
    std::uint32_t virtualID = 0;
    std::string category;
    std::vector<std::string> sourceMods;
};

// Split one CSV line into fields (RFC 4180: quoted fields, "" escapes, commas
// inside quotes).
std::vector<std::string> split_csv_line(const std::string& line);

// Load all dummy slot mappings from the CSV file.
// Returns true on success, false on failure.
bool load_csv_slots(const std::string& path, std::vector<CSVSlot>& out);

// Find the CSV slot that lists pluginName (case-insensitive), or nullptr.
const CSVSlot* find_csv_slot_for_plugin(const std::vector<CSVSlot>& slots, const std::string& pluginName);
