#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "mapping.hpp"   // ModuleDescriptor
#include "records.hpp"   // RawRecord, RecordPayload

// TES4 header flags (Fallout 4)
constexpr std::uint32_t kTES4Flag_Master    = 0x00000001u;  // ESM
constexpr std::uint32_t kTES4Flag_Localized = 0x00000080u;
constexpr std::uint32_t kTES4Flag_Light     = 0x00000200u;  // ESL ("light master")

// Parsed TES4 header information.
struct PluginHeaderInfo
{
    std::uint32_t flags = 0;
    std::vector<std::string> masters;

    bool IsLight(const std::string& fileName) const;
    bool IsMaster(const std::string& fileName) const;
};

// Resolve a plugin filename to its full path in Data\ (empty if not found).
std::filesystem::path find_plugin_path(const std::string& moduleName);

// Read only the TES4 header of a plugin (flags + master list).
bool read_plugin_header(const std::filesystem::path& path, PluginHeaderInfo& out);

// Discover BA2 archives for a module (optional asset mounting support)
std::vector<std::string> discover_ba2s(const std::string& moduleName);

// Scan plugin metadata (TES4 header, ESL flag, master list, BA2s).
// Does NOT touch the runtime load-order fields (isActive / indices).
bool scan_plugin_metadata(const std::string& moduleName, ModuleDescriptor& out);

// Scan plugin records (KYWD / WEAP / ARMO / LVLI).
// Overload 1: legacy form, does not propagate worldspace flag.
// Overload 2: preferred form. Sets module.containsWorldspace, caches the result
//             in module.records and only parses the file once per module.
std::vector<RawRecord> scan_plugin_records(const std::string& moduleName);
const std::vector<RawRecord>& scan_plugin_records(const std::string& moduleName, ModuleDescriptor& module);

// Forget per-session caches (BA2 index). Call after SetDataRoots().
void ResetScannerCaches();

std::string FourCCToString(std::uint32_t sig);
