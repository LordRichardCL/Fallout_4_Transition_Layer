#pragma once

// ============================================================================
// Address-independent file redirection
//
// Wraps Fallout4.exe's own kernel32 imports (CreateFileW, CreateFileA and
// GetPrivateProfileStringA) by swapping their import-table entries - the
// technique Multiplexer Renewed's Archive Loader proved in game. No game
// addresses, no Address Library, works under Mod Organizer 2 (whose USVFS
// sits below these calls and still resolves every path we hand on).
//
//   * Data\\Dummy_*.esp            -> the compiled dummy plugin
//   * ...\\Fallout4\\plugins.txt     -> plugins.txt with the compiled plugins
//                                     switched off and the dummies switched on
//   * [Archive] sResourceArchiveList2 -> the compiled plugins' BA2s appended
// ============================================================================

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct RedirectConfig
{
    // lower-case plugin file name -> compiled file
    std::vector<std::pair<std::string, std::filesystem::path>> plugins;
    std::filesystem::path pluginsTxt;           // empty: not redirected
    std::vector<std::string> archives;          // appended to sResourceArchiveList2
};

struct RedirectStats
{
    std::uint32_t pluginOpens = 0;              // compiled dummies served
    std::uint32_t pluginsTxtOpens = 0;          // plugins.txt served
    std::uint32_t archiveListReads = 0;         // archive list extended
    std::uint32_t archiveListTooLong = 0;       // could not extend (buffer full)
};

// Install the wrappers. Returns false if Fallout4.exe's imports could not be
// patched (the plugin then stays inactive and says so).
bool InstallFileRedirects(const RedirectConfig& config, std::string& error);

RedirectStats GetRedirectStats();
bool FileRedirectsInstalled();

// The value appended to sResourceArchiveList2 (", a.ba2, b.ba2"), exposed for tests.
std::string ArchiveListSuffix();

// ----------------------------------------------------------------------------
// Full archive list (port of Multiplexer Renewed's Archive Loader)
//
// The game reads sResourceArchiveList2 into a 1,024-byte buffer and keeps only
// 1,023 characters. When a setup's list is longer, the plugin watches the
// game's INI read, and when the game opens its first BA2 (every INI read is
// over) it finds the game's own setting - a pointer to exactly the text the
// game received, with the setting's name beside it - and points it at the
// full list; the game's own code then registers every archive. At game data
// ready the original value is put back. No game addresses. Nothing is changed
// unless the setting is identified with certainty. Defers to Renewed's
// MultiplexerArchiveLoader.dll when that is loaded.
// ----------------------------------------------------------------------------
bool InstallArchiveListSupply(const std::string& fullList, std::string& error);
void RestoreArchiveListSetting();          // call at GameDataReady
std::string ArchiveListSupplyStatus();

// Documents\\My Games\\Fallout4 (where the game reads its INIs).
std::filesystem::path DocumentsFallout4Dir();
