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
std::filesystem::path GameRootDir();        // <game folder> (contains Fallout4.exe)
std::filesystem::path DataDir();            // ...\Fallout 4\Data
std::filesystem::path MultiplexerDir();     // ...\Data\F4SE\Plugins\Multiplexer (created on demand)
std::filesystem::path MultiplexerFile(const char* fileName);
