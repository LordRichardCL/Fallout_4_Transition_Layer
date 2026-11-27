#include "pch.h"
#include "mo2.hpp"

#include "utils.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace mo2
{
    namespace
    {
        using Ini = std::map<std::string, std::map<std::string, std::string>>;   // lower section -> lower key -> value

        Ini ReadIni(const fs::path& path)
        {
            Ini ini;
            std::ifstream in(path, std::ios::binary);
            std::string line, section;
            while (std::getline(in, line)) {
                if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF)
                    line.erase(0, 3);
                line = trim(line);
                if (line.empty() || line[0] == ';' || line[0] == '#')
                    continue;
                if (line.front() == '[' && line.back() == ']') {
                    section = to_lower(line.substr(1, line.size() - 2));
                    continue;
                }
                const auto eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
                std::string key = to_lower(trim(line.substr(0, eq)));
                // Qt writes some keys as "Settings\\key" in [General]-less files.
                const auto bs = key.find_last_of('\\');
                std::string sec = section;
                if (bs != std::string::npos) {
                    sec = key.substr(0, bs);
                    key = key.substr(bs + 1);
                }
                ini[sec][key] = trim(line.substr(eq + 1));
            }
            return ini;
        }

        std::string Get(const Ini& ini, const char* section, const char* key)
        {
            auto s = ini.find(section);
            if (s == ini.end())
                return {};
            auto k = s->second.find(key);
            return k == s->second.end() ? std::string() : DecodeValue(k->second);
        }

        fs::path ToPath(std::string s)
        {
#ifndef _WIN32
            std::replace(s.begin(), s.end(), '\\', '/');
#endif
            return fs::u8path(s);
        }

        fs::path Directory(const Ini& ini, const fs::path& base, const char* key, const char* fallback)
        {
            std::string v = Get(ini, "settings", key);
            if (v.empty())
                return base / fallback;
            const auto pos = v.find("%BASE_DIR%");
            if (pos != std::string::npos)
                v.replace(pos, 10, base.u8string());
            return ToPath(v);
        }

        std::vector<std::string> ReadLines(const fs::path& p)
        {
            std::vector<std::string> out;
            std::ifstream in(p, std::ios::binary);
            std::string line;
            while (std::getline(in, line)) {
                if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF)
                    line.erase(0, 3);
                line = trim(line);
                if (!line.empty() && line[0] != '#')
                    out.push_back(line);
            }
            return out;
        }
    }

    std::string DecodeValue(std::string v)
    {
        v = trim(v);
        if (v.rfind("@ByteArray(", 0) == 0 && !v.empty() && v.back() == ')')
            v = v.substr(11, v.size() - 12);
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
        std::string out;
        for (std::size_t i = 0; i < v.size(); ++i) {
            if (v[i] == '\\' && i + 1 < v.size() && v[i + 1] == '\\') {
                out.push_back('\\');
                ++i;
            }
            else {
                out.push_back(v[i]);
            }
        }
        return out;
    }

    std::vector<Instance> FindInstances(const fs::path& localAppData)
    {
        std::vector<Instance> out;
        std::error_code ec;
        for (fs::directory_iterator it(localAppData / "ModOrganizer", ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code dec;
            if (!it->is_directory(dec))
                continue;
            const fs::path ini = it->path() / "ModOrganizer.ini";
            if (!fs::is_regular_file(ini, dec))
                continue;
            const std::string game = to_lower(Get(ReadIni(ini), "general", "gamename"));
            if (!game.empty() && game != "fallout 4")
                continue;   // e.g. Fallout 4 VR, Skyrim
            Instance inst;
            inst.dir = it->path();
            inst.name = it->path().filename().u8string();
            out.push_back(std::move(inst));
        }
        std::sort(out.begin(), out.end(), [](const Instance& a, const Instance& b) { return a.name < b.name; });
        return out;
    }

    std::string Load(const fs::path& where, Setup& out)
    {
        out = Setup{};
        std::error_code ec;
        fs::path dir = fs::is_regular_file(where, ec) ? where.parent_path() : where;
        const fs::path iniPath = dir / "ModOrganizer.ini";
        if (!fs::is_regular_file(iniPath, ec))
            return "ModOrganizer.ini not found in " + dir.u8string();

        const Ini ini = ReadIni(iniPath);
        out.instanceDir = dir;

        fs::path base = dir;
        if (std::string b = Get(ini, "settings", "base_directory"); !b.empty())
            base = ToPath(b);

        const std::string game = Get(ini, "general", "gamepath");
        if (game.empty())
            return "the MO2 instance does not define gamePath";
        out.gamePath = ToPath(game);
        out.modsPath = Directory(ini, base, "mod_directory", "mods");
        out.overwritePath = Directory(ini, base, "overwrite_directory", "overwrite");
        out.profilesPath = Directory(ini, base, "profiles_directory", "profiles");

        for (fs::directory_iterator it(out.profilesPath, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code dec;
            if (it->is_directory(dec))
                out.profiles.push_back(it->path().filename().u8string());
        }
        std::sort(out.profiles.begin(), out.profiles.end());
        if (out.profiles.empty())
            return "no profiles found in " + out.profilesPath.u8string();

        out.selectedProfile = Get(ini, "general", "selected_profile");
        if (std::find(out.profiles.begin(), out.profiles.end(), out.selectedProfile) == out.profiles.end())
            out.selectedProfile = out.profiles.front();
        return {};
    }

    std::vector<Mod> ReadModList(const Setup& setup, const std::string& profile)
    {
        std::vector<Mod> mods;
        for (const auto& line : ReadLines(setup.profilesPath / fs::u8path(profile) / "modlist.txt")) {
            const char flag = line[0];
            const std::string name = line.substr(1);
            if (flag == '*' || iends_with(name, "_separator"))
                continue;   // unmanaged entries (DLC, CC) and separators
            mods.push_back({ name, flag == '+' });
        }
        return mods;   // modlist.txt lists the highest priority first
    }

    std::vector<fs::path> DataRoots(const Setup& setup, const std::string& profile)
    {
        std::vector<fs::path> roots;
        roots.push_back(setup.overwritePath);
        for (const auto& m : ReadModList(setup, profile))
            if (m.enabled)
                roots.push_back(setup.modsPath / fs::u8path(m.name));
        roots.push_back(setup.gamePath / "Data");
        return roots;
    }

    fs::path PluginsTxt(const Setup& setup, const std::string& profile)
    {
        return setup.profilesPath / fs::u8path(profile) / "plugins.txt";
    }

    fs::path ProfileIniDir(const Setup& setup, const std::string& profile)
    {
        const fs::path dir = setup.profilesPath / fs::u8path(profile);
        const std::string local = to_lower(Get(ReadIni(dir / "settings.ini"), "general", "localsettings"));
        return local == "true" ? dir : fs::path();
    }
}
