#include "pch.h"
#include "utils.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>
#include <unordered_set>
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

std::filesystem::path LocalAppDataDir()
{
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf))
        return {};
    return std::filesystem::path(buf);
}

static std::filesystem::path g_gameRootOverride;
static std::filesystem::path g_multiplexerDirOverride;
static std::vector<std::filesystem::path> g_dataRoots;

void SetGameRootOverride(const std::filesystem::path& root) { g_gameRootOverride = root; }
void SetMultiplexerDirOverride(const std::filesystem::path& dir) { g_multiplexerDirOverride = dir; }

std::filesystem::path GameRootDir()
{
    if (!g_gameRootOverride.empty())
        return g_gameRootOverride;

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
    std::filesystem::path dir = !g_multiplexerDirOverride.empty()
        ? g_multiplexerDirOverride
        : DataDir() / "F4SE" / "Plugins" / "Multiplexer";

    std::error_code ec;
    std::filesystem::create_directories(dir, ec); // no-op if it already exists
    return dir;
}

std::filesystem::path MultiplexerFile(const char* fileName)
{
    return MultiplexerDir() / fileName;
}

void SetDataRoots(std::vector<std::filesystem::path> roots)
{
    g_dataRoots = std::move(roots);
}

const std::vector<std::filesystem::path>& DataRoots()
{
    static std::vector<std::filesystem::path> single;
    if (!g_dataRoots.empty())
        return g_dataRoots;
    single.assign(1, DataDir());
    return single;
}

std::filesystem::path ResolveDataPath(const std::filesystem::path& relative)
{
    std::error_code ec;
    for (const auto& root : DataRoots()) {
        std::filesystem::path p = root / relative;
        if (std::filesystem::exists(p, ec))
            return p;
    }
    return {};
}

std::vector<std::pair<std::string, std::filesystem::path>> ListDataFolder(const std::filesystem::path& relative)
{
    std::vector<std::pair<std::string, std::filesystem::path>> out;
    std::unordered_set<std::string> seen;

    for (const auto& root : DataRoots()) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(root / relative, std::filesystem::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
        {
            std::error_code fec;
            if (!it->is_regular_file(fec))
                continue;
            std::string lower = to_lower(it->path().filename().string());
            if (seen.insert(lower).second)
                out.emplace_back(std::move(lower), it->path());
        }
    }
    return out;
}

// ----------------------------------------------------------------------------
// INI helpers
// ----------------------------------------------------------------------------

namespace
{
    std::vector<std::string> ReadLinesKeepAll(const std::filesystem::path& file)
    {
        std::vector<std::string> lines;
        std::ifstream in(file, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            lines.push_back(line);
        }
        if (!lines.empty() && lines[0].size() >= 3 && static_cast<unsigned char>(lines[0][0]) == 0xEF)
            lines[0].erase(0, 3);
        return lines;
    }

    bool IsSection(const std::string& t, std::string& name)
    {
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            name = t.substr(1, t.size() - 2);
            return true;
        }
        return false;
    }

    bool IsKey(const std::string& t, const std::string& key)
    {
        if (t.empty() || t[0] == ';' || t[0] == '#')
            return false;
        const auto eq = t.find('=');
        return eq != std::string::npos && iequals(trim(t.substr(0, eq)), key);
    }

    bool WriteLines(const std::filesystem::path& file, const std::vector<std::string>& lines)
    {
        std::string out;
        for (const auto& l : lines)
            out += l + "\r\n";
        return WriteFileAtomic(file, out);
    }
}

std::string ReadIniValue(const std::filesystem::path& file, const std::string& section, const std::string& key, bool* found)
{
    if (found)
        *found = false;
    std::string current;
    for (const auto& raw : ReadLinesKeepAll(file)) {
        const std::string t = trim(raw);
        std::string name;
        if (IsSection(t, name)) {
            current = name;
            continue;
        }
        if (iequals(current, section) && IsKey(t, key)) {
            if (found)
                *found = true;
            return trim(t.substr(t.find('=') + 1));
        }
    }
    return {};
}

bool WriteIniValue(const std::filesystem::path& file, const std::string& section, const std::string& key, const std::string& value)
{
    std::vector<std::string> lines = ReadLinesKeepAll(file);
    std::string current;
    int header = -1, last = -1;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        std::string name;
        if (IsSection(t, name)) {
            current = name;
            if (iequals(name, section))
                header = last = static_cast<int>(i);
            continue;
        }
        if (!iequals(current, section))
            continue;
        if (!t.empty())
            last = static_cast<int>(i);
        if (IsKey(t, key)) {
            lines[i] = key + "=" + value;
            return WriteLines(file, lines);
        }
    }
    if (header < 0) {
        if (!lines.empty() && !trim(lines.back()).empty())
            lines.push_back("");
        lines.push_back("[" + section + "]");
        lines.push_back(key + "=" + value);
    }
    else {
        lines.insert(lines.begin() + last + 1, key + "=" + value);
    }
    return WriteLines(file, lines);
}

bool RemoveIniValue(const std::filesystem::path& file, const std::string& section, const std::string& key)
{
    std::vector<std::string> lines = ReadLinesKeepAll(file);
    std::string current;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        std::string name;
        if (IsSection(t, name)) {
            current = name;
            continue;
        }
        if (iequals(current, section) && IsKey(t, key)) {
            lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i));
            return WriteLines(file, lines);
        }
    }
    return true;
}

std::string ReadWholeFile(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool WriteFileAtomic(const std::filesystem::path& file, const std::string& content)
{
    std::error_code ec;
    if (file.has_parent_path())
        std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path tmp = file;
    tmp += ".mxtmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out)
            return false;
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {   // e.g. target locked: fall back to an in-place write
        std::filesystem::remove(tmp, ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        return static_cast<bool>(out);
    }
    return true;
}

bool CopyFileAtomic(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::ifstream in(from, std::ios::binary);
    if (!in)
        return false;
    return WriteFileAtomic(to, ReadWholeFile(from));
}
