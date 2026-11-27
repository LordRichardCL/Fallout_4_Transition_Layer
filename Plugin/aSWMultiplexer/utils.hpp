#pragma once

#include <filesystem>
#include <string>
#include <vector>

// Read a CSV file into a vector of raw lines.
// Returns an empty vector on failure.
std::vector<std::string> read_csv_lines(const std::string& path);

// Trim leading and trailing whitespace from a string.
std::string trim(const std::string& s);

// ASCII lower-case copy (plugin names are case-insensitive on Windows).
std::string to_lower(std::string s);

// Case-insensitive ASCII string comparison.
bool iequals(const std::string& a, const std::string& b);

// True if 'name' ends with 'suffix' (case-insensitive).
bool iends_with(const std::string& name, const std::string& suffix);

// ----------------------------------------------------------------------------
// Path helpers
//
// All paths are resolved from the directory that contains Fallout4.exe rather
// than from the current working directory. Some launchers (and MO2 when
// started from a shortcut) do not set the CWD to the game folder, which made
// the previous hard-coded relative "Data\\..." paths fail silently.
// ----------------------------------------------------------------------------
std::filesystem::path LocalAppDataDir();     // %LOCALAPPDATA%
std::filesystem::path GameRootDir();        // <game folder> (contains Fallout4.exe)
std::filesystem::path DataDir();            // ...\Fallout 4\Data
std::filesystem::path MultiplexerDir();     // ...\Data\F4SE\Plugins\Multiplexer (created on demand)
std::filesystem::path MultiplexerFile(const char* fileName);

// ----------------------------------------------------------------------------
// Small INI helpers (own parser: same result in game, in the CSV Builder and
// in tests; GetPrivateProfileString resolves relative paths differently).
// ----------------------------------------------------------------------------
std::string ReadIniValue(const std::filesystem::path& file, const std::string& section, const std::string& key, bool* found = nullptr);
bool WriteIniValue(const std::filesystem::path& file, const std::string& section, const std::string& key, const std::string& value);
bool RemoveIniValue(const std::filesystem::path& file, const std::string& section, const std::string& key);

// Write a file via a temporary + rename so a crash never leaves half a file.
bool WriteFileAtomic(const std::filesystem::path& file, const std::string& content);
bool CopyFileAtomic(const std::filesystem::path& from, const std::filesystem::path& to);
std::string ReadWholeFile(const std::filesystem::path& file);

// Overrides for tools that run outside the game (CSV Builder GUI). In the
// game none of these are set and the defaults above apply.
void SetGameRootOverride(const std::filesystem::path& root);
void SetMultiplexerDirOverride(const std::filesystem::path& dir);   // where outputs are written

// ----------------------------------------------------------------------------
// Virtual Data folder
//
// Inside the game Data\ is a single folder (Mod Organizer 2's USVFS already
// presents every enabled mod there). Outside the game - the CSV Builder - an
// MO2 profile is resolved the way MO2 does it: overwrite first, then enabled
// mods from highest to lowest priority, then the real Data folder.
// ----------------------------------------------------------------------------
void SetDataRoots(std::vector<std::filesystem::path> rootsHighestPriorityFirst);
const std::vector<std::filesystem::path>& DataRoots();

// Resolve a path relative to Data (e.g. "Foo.esp", "F4SE\\Plugins") to the
// file/folder that wins. Empty if none exists.
std::filesystem::path ResolveDataPath(const std::filesystem::path& relative);

// Files directly inside a Data-relative folder across all roots (the
// winning copy of each file name, lower-cased name -> full path).
std::vector<std::pair<std::string, std::filesystem::path>> ListDataFolder(const std::filesystem::path& relative);
