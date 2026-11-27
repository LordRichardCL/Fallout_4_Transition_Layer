#include "pch.h"
#include "utils.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>
#include <windows.h>

// Read a CSV file into a vector of raw lines.
std::vector<std::string> read_csv_lines(const std::string& path)
{
    std::ifstream file(path);
    std::vector<std::string> lines;

    if (!file.is_open())
        return lines;

    std::string line;
    while (std::getline(file, line)) {
        lines.push_back(line);
    }

    return lines;
}

// Trim leading and trailing whitespace.
std::string trim(const std::string& s)
{
    const char* whitespace = " \t\n\r\f\v";

    size_t start = s.find_first_not_of(whitespace);
    if (start == std::string::npos)
        return "";

    size_t end = s.find_last_not_of(whitespace);
    return s.substr(start, end - start + 1);
}

std::string to_lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool iequals(const std::string& a, const std::string& b)
{
    if (a.size() != b.size())
        return false;

    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool iends_with(const std::string& name, const std::string& suffix)
{
    if (name.size() < suffix.size())
        return false;
    return iequals(name.substr(name.size() - suffix.size()), suffix);
}

// ----------------------------------------------------------------------------
// Path helpers
// ----------------------------------------------------------------------------

std::filesystem::path GameRootDir()
{
    static std::filesystem::path cached;
    if (!cached.empty())
        return cached;

    wchar_t buf[MAX_PATH * 4] = {};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) {
        // Fall back to the CWD; this matches the old behaviour.
        cached = std::filesystem::current_path();
    }
    else {
        cached = std::filesystem::path(buf).parent_path();
    }
    return cached;
}

std::filesystem::path DataDir()
{
    return GameRootDir() / "Data";
}

std::filesystem::path MultiplexerDir()
{
    std::filesystem::path dir = DataDir() / "F4SE" / "Plugins" / "Multiplexer";

    std::error_code ec;
    std::filesystem::create_directories(dir, ec); // no-op if it already exists
    return dir;
}

std::filesystem::path MultiplexerFile(const char* fileName)
{
    return MultiplexerDir() / fileName;
}
