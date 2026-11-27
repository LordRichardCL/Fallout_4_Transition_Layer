#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

// ============================================================================
// Runtime load order resolver
//
// The rewrite layer needs the *runtime* index of every multiplexed plugin
// (0x00-0xFD for full plugins, FE:000-FFF for light plugins) and of every
// dummy plugin. The previous version never filled ModuleDescriptor::
// originalFileIndex (so it stayed 0x00 = Fallout4.esm, which made the hook
// rewrite base-game forms) and invented ESL slots by hashing file names.
//
// F4SEPlugin_Load runs before the engine has built its own load order, so the
// order is rebuilt the same way the engine does:
//   1. Implicit masters (Fallout4.esm + official DLC present in Data)
//   2. Creation Club plugins listed in Fallout4.ccc (present in Data)
//   3. Active ('*'-prefixed) entries in %LOCALAPPDATA%\Fallout4\plugins.txt
//   4. Masters (ESM flag / .esm / .esl) are sorted ahead of non-masters
//   5. Full plugins get 00..FD, light plugins get FE:000..FE:FFF
//
// MO2 virtualises both Data\ and plugins.txt inside the game process, so the
// same code works for MO2, Vortex and manual installs.
// ============================================================================

struct LoadOrderEntry
{
    std::string   name;
    bool          isLight = false;
    bool          isMaster = false;
    bool          isImplicit = false;  // base game, DLC or Creation Club: never multiplexed
    std::uint8_t  fileIndex = 0xFF;    // valid when !isLight
    std::uint16_t lightIndex = 0xFFFF; // valid when isLight
    std::vector<std::string> masters;
};

// Where the load order comes from. Empty paths mean the in-game defaults:
// %LOCALAPPDATA%\Fallout4\plugins.txt and <game>\Fallout4.ccc.
// The CSV Builder points pluginsTxt at an MO2 profile's plugins.txt.
struct LoadOrderSources
{
    std::filesystem::path pluginsTxt;
    std::filesystem::path cccFile;

    // Plugins listed in plugins.txt that count as active even without '*'
    // (the plugins a completed setup switched off: the load order is always
    // evaluated as the user arranged it, before setup).
    std::vector<std::string> forceActive;
};

class LoadOrder
{
public:
    // Build from disk. Returns false if plugins.txt could not be read
    // (the order then only contains implicit masters + CC content).
    bool Build(const LoadOrderSources& sources = {});

    // Path of the plugins.txt that was read by the last Build().
    const std::filesystem::path& PluginsTxtPath() const { return m_pluginsTxt; }

    const LoadOrderEntry* Find(const std::string& pluginName) const;

    // Convert a FormID as stored inside 'plugin' (master-relative high byte)
    // to the runtime FormID. Returns 0 if it cannot be resolved.
    std::uint32_t FileToRuntimeFormID(const LoadOrderEntry& plugin, std::uint32_t fileFormID) const;

    const std::vector<LoadOrderEntry>& Entries() const { return m_entries; }

    void DumpToLog() const;

private:
    std::vector<LoadOrderEntry> m_entries;
    std::filesystem::path m_pluginsTxt;
    std::unordered_map<std::string, std::size_t> m_byLowerName;
};

// Global instance, built once in F4SEPlugin_Load.
LoadOrder& GetLoadOrder();
