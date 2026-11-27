#include "pch.h"
#include "loadorder.hpp"

#include "log.hpp"
#include "scanner.hpp"
#include "utils.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace fs = std::filesystem;

namespace
{
    // Official masters, in the order the engine loads them.
    const char* const kImplicitMasters[] = {
        "Fallout4.esm",
        "DLCRobot.esm",
        "DLCworkshop01.esm",
        "DLCCoast.esm",
        "DLCworkshop02.esm",
        "DLCworkshop03.esm",
        "DLCNukaWorld.esm",
        "DLCUltraHighResolution.esm",
    };

    std::string StripLine(std::string line)
    {
        // UTF-8 BOM
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);
        return trim(line);
    }

    bool PluginExists(const std::string& name)
    {
        return !find_plugin_path(name).empty();
    }
}

LoadOrder& GetLoadOrder()
{
    static LoadOrder instance;
    return instance;
}

bool LoadOrder::Build(const LoadOrderSources& sources)
{
    m_entries.clear();
    m_byLowerName.clear();

    std::vector<std::string> ordered;
    std::unordered_set<std::string> seen;
    std::unordered_set<std::string> implicitSet;

    auto add = [&](const std::string& name) {
        std::string lower = to_lower(name);
        if (seen.insert(lower).second)
            ordered.push_back(name);
    };

    // 1. Implicit masters
    for (const char* m : kImplicitMasters) {
        if (PluginExists(m)) {
            add(m);
            implicitSet.insert(to_lower(m));
        }
    }

    // 2. Creation Club content
    {
        std::ifstream ccc(sources.cccFile.empty() ? GameRootDir() / "Fallout4.ccc" : sources.cccFile);
        std::string line;
        while (ccc && std::getline(ccc, line)) {
            line = StripLine(line);
            if (!line.empty() && line[0] != '#' && PluginExists(line)) {
                add(line);
                implicitSet.insert(to_lower(line));
            }
        }
    }

    // 3. plugins.txt
    bool pluginsTxtRead = false;
    {
        const fs::path appData = LocalAppDataDir();
        const fs::path pluginsTxt = !sources.pluginsTxt.empty() ? sources.pluginsTxt
            : appData.empty() ? fs::path() : appData / "Fallout4" / "plugins.txt";
        m_pluginsTxt = pluginsTxt;

        std::ifstream in(pluginsTxt);
        if (in) {
            pluginsTxtRead = true;
            std::string line;
            std::unordered_set<std::string> forced;
            for (const auto& f : sources.forceActive)
                forced.insert(to_lower(f));
            while (std::getline(in, line)) {
                line = StripLine(line);
                if (line.empty() || line[0] == '#')
                    continue;
                const bool active = line[0] == '*';
                std::string name = trim(active ? line.substr(1) : line);
                if (!active && !forced.count(to_lower(name)))
                    continue; // disabled plugins
                if (!name.empty() && PluginExists(name))
                    add(name);
            }
            logf("LoadOrder: read %s", pluginsTxt.string().c_str());
        }
        else {
            logf("LoadOrder: WARNING - could not read plugins.txt (%s). "
                 "Only implicit masters and CC content are known.",
                 pluginsTxt.string().c_str());
        }
    }

    // Read headers.
    std::vector<LoadOrderEntry> entries;
    entries.reserve(ordered.size());
    for (const auto& name : ordered) {
        LoadOrderEntry e;
        e.name = name;
        e.isImplicit = implicitSet.count(to_lower(name)) > 0;

        PluginHeaderInfo info;
        if (read_plugin_header(find_plugin_path(name), info)) {
            e.isLight = info.IsLight(name);
            e.isMaster = info.IsMaster(name);
            e.masters = std::move(info.masters);
        }
        else {
            logf("LoadOrder: WARNING - could not read header of '%s'.", name.c_str());
            e.isLight = iends_with(name, ".esl");
            e.isMaster = iends_with(name, ".esm") || e.isLight;
        }
        entries.push_back(std::move(e));
    }

    // 4. Masters before non-masters (stable).
    std::stable_partition(entries.begin(), entries.end(),
        [](const LoadOrderEntry& e) { return e.isMaster; });

    // 5. Assign indices.
    std::uint32_t nextFull = 0;
    std::uint32_t nextLight = 0;
    for (auto& e : entries) {
        if (e.isLight) {
            if (nextLight > 0xFFF) {
                logf("LoadOrder: WARNING - more than 4096 light plugins; '%s' gets no slot.", e.name.c_str());
                continue;
            }
            e.lightIndex = static_cast<std::uint16_t>(nextLight++);
        }
        else {
            if (nextFull > 0xFD) {
                logf("LoadOrder: WARNING - more than 254 full plugins; '%s' gets no index.", e.name.c_str());
                continue;
            }
            e.fileIndex = static_cast<std::uint8_t>(nextFull++);
        }

        m_byLowerName.emplace(to_lower(e.name), m_entries.size());
        m_entries.push_back(std::move(e));
    }

    logf("LoadOrder: %zu active plugins (%u full, %u light).",
        m_entries.size(), nextFull, nextLight);

    return pluginsTxtRead;
}

const LoadOrderEntry* LoadOrder::Find(const std::string& pluginName) const
{
    auto it = m_byLowerName.find(to_lower(pluginName));
    return it == m_byLowerName.end() ? nullptr : &m_entries[it->second];
}

std::uint32_t LoadOrder::FileToRuntimeFormID(const LoadOrderEntry& plugin, std::uint32_t fileFormID) const
{
    const std::uint32_t hi = fileFormID >> 24;
    const std::uint32_t local = fileFormID & 0x00FFFFFFu;

    const LoadOrderEntry* owner = nullptr;
    if (hi < plugin.masters.size())
        owner = Find(plugin.masters[hi]);
    else
        owner = &plugin; // high byte == master count -> the plugin itself

    if (!owner)
        return 0;

    if (owner->isLight) {
        if (owner->lightIndex > 0xFFF)
            return 0;
        return 0xFE000000u | (std::uint32_t(owner->lightIndex) << 12) | (local & 0x0FFFu);
    }

    if (owner->fileIndex == 0xFF)
        return 0;
    return (std::uint32_t(owner->fileIndex) << 24) | local;
}

void LoadOrder::DumpToLog() const
{
    logf("LoadOrder: ---- resolved runtime load order ----");
    for (const auto& e : m_entries) {
        if (e.isLight)
            logf("  FE:%03X  %s", e.lightIndex, e.name.c_str());
        else
            logf("  %02X      %s", e.fileIndex, e.name.c_str());
    }
    logf("LoadOrder: -------------------------------------");
}
