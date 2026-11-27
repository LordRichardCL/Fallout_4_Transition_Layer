#include "pch.h"
#include "builder.hpp"

#include "autoroute.hpp"
#include "compiler.hpp"
#include "config.hpp"
#include "identity.h"
#include "loadorder.hpp"
#include "log.hpp"
#include "scanner.hpp"
#include "utils.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace builder
{
    namespace
    {
        const fs::path kMultiplexerRel = fs::path("F4SE") / "Plugins" / "Multiplexer";

        std::string ReadText(const fs::path& p)
        {
            std::ifstream in(p, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            return ss.str();
        }

        // Plugin names in a protected_plugins.json (same rules as the DLL).
        std::vector<std::string> JsonPluginNames(const std::string& json)
        {
            std::vector<std::string> names;
            for (std::size_t i = 0; i < json.size(); ++i) {
                if (json[i] != '"')
                    continue;
                std::string v;
                for (++i; i < json.size() && json[i] != '"'; ++i) {
                    if (json[i] == '\\' && i + 1 < json.size())
                        ++i;
                    v.push_back(json[i]);
                }
                v = trim(v);
                if (iends_with(v, ".esp") || iends_with(v, ".esm") || iends_with(v, ".esl"))
                    names.push_back(v);
            }
            return names;
        }

        std::string IniValue(const fs::path& file, const std::string& section, const std::string& key, bool& found)
        {
            found = false;
            std::ifstream in(file, std::ios::binary);
            std::string line, current;
            while (std::getline(in, line)) {
                line = trim(line);
                if (line.empty() || line[0] == ';' || line[0] == '#')
                    continue;
                if (line.front() == '[' && line.back() == ']') {
                    current = line.substr(1, line.size() - 2);
                    continue;
                }
                const auto eq = line.find('=');
                if (eq != std::string::npos && iequals(current, section) && iequals(trim(line.substr(0, eq)), key)) {
                    found = true;
                    return trim(line.substr(eq + 1));
                }
            }
            return {};
        }
    }

    fs::path DefaultOutputDir(const Config& cfg, std::string* error)
    {
        if (cfg.kind == InstallKind::ModOrganizer2) {
            mo2::Setup setup;
            std::string err = mo2::Load(cfg.mo2Instance, setup);
            if (!err.empty()) {
                if (error) *error = err;
                return {};
            }
            return setup.overwritePath / kMultiplexerRel;
        }
        return cfg.gamePath / "Data" / kMultiplexerRel;
    }

    std::size_t ArchiveBudgetFromIni(const fs::path& iniDir)
    {
        constexpr std::size_t kLimit = 1023;
        std::string value = "Fallout4 - Animations.ba2";   // Fallout4_Default.ini
        for (const char* name : { "Fallout4Custom.ini", "Fallout4.ini" }) {
            bool found = false;
            std::string v = IniValue(iniDir / name, "Archive", "sResourceArchiveList2", found);
            if (found) {
                value = v;
                break;
            }
        }
        return value.size() >= kLimit ? 0 : kLimit - value.size();
    }

    bool WriteIniValue(const fs::path& file, const std::string& section, const std::string& key, const std::string& value)
    {
        std::vector<std::string> lines;
        {
            std::ifstream in(file, std::ios::binary);
            std::string line;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                lines.push_back(line);
            }
        }

        std::string current;
        int sectionEnd = -1;
        bool done = false;
        for (std::size_t i = 0; i < lines.size() && !done; ++i) {
            const std::string t = trim(lines[i]);
            if (!t.empty() && t.front() == '[' && t.back() == ']') {
                current = t.substr(1, t.size() - 2);
                continue;
            }
            if (!iequals(current, section))
                continue;
            sectionEnd = static_cast<int>(i);
            const auto eq = t.find('=');
            if (eq != std::string::npos && t[0] != ';' && iequals(trim(t.substr(0, eq)), key)) {
                lines[i] = key + "=" + value;
                done = true;
            }
        }
        if (!done) {
            int headerAt = -1;
            for (std::size_t i = 0; i < lines.size(); ++i)
                if (iequals(trim(lines[i]), "[" + section + "]"))
                    headerAt = static_cast<int>(i);
            if (headerAt < 0) {
                if (!lines.empty() && !trim(lines.back()).empty())
                    lines.push_back("");
                lines.push_back("[" + section + "]");
                lines.push_back(key + "=" + value);
            }
            else {
                const int at = std::max(headerAt, sectionEnd) + 1;
                lines.insert(lines.begin() + at, key + "=" + value);
            }
        }

        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        for (const auto& l : lines)
            out << l << "\r\n";
        return static_cast<bool>(out);
    }

    Preview RunPreview(const Config& cfg)
    {
        Preview pv;

        // ---- Resolve the install --------------------------------------
        fs::path gamePath = cfg.gamePath;
        fs::path pluginsTxt;
        fs::path iniDir = cfg.documentsFallout4;
        std::vector<fs::path> roots;

        if (cfg.kind == InstallKind::ModOrganizer2) {
            mo2::Setup setup;
            std::string err = mo2::Load(cfg.mo2Instance, setup);
            if (!err.empty()) {
                pv.error = err;
                return pv;
            }
            const std::string profile = cfg.mo2Profile.empty() ? setup.selectedProfile : cfg.mo2Profile;
            gamePath = setup.gamePath;
            roots = mo2::DataRoots(setup, profile);
            pluginsTxt = mo2::PluginsTxt(setup, profile);
            if (fs::path local = mo2::ProfileIniDir(setup, profile); !local.empty())
                iniDir = local;
        }
        else {
            if (gamePath.empty()) {
                pv.error = "Set the Fallout 4 folder.";
                return pv;
            }
            roots = { gamePath / "Data" };
            pluginsTxt = cfg.localAppData / "Fallout4" / "plugins.txt";
        }

        std::error_code ec;
        if (!fs::is_regular_file(gamePath / "Data" / "Fallout4.esm", ec)) {
            pv.error = "Fallout4.esm not found in " + (gamePath / "Data").u8string();
            return pv;
        }
        if (!fs::is_regular_file(pluginsTxt, ec)) {
            pv.error = "plugins.txt not found: " + pluginsTxt.u8string();
            return pv;
        }

        pv.outputDir = cfg.outputDir.empty() ? DefaultOutputDir(cfg) : cfg.outputDir;
        pv.pluginsTxt = pluginsTxt;
        pv.dataRoots = roots;

        // ---- Point the shared core at this install ----------------------
        SetGameRootOverride(gamePath);
        SetDataRoots(roots);
        SetMultiplexerDirOverride(pv.outputDir);
        ResetScannerCaches();

        std::vector<fs::path> whitelist;
        for (const auto& rel : { kMultiplexerRel / "protected_plugins.json",
                                 kMultiplexerRel / "extern" / "Whitelist" / "protected_plugins.json" })
            if (fs::path p = ResolveDataPath(rel); !p.empty())
                whitelist.push_back(p);
        if (whitelist.empty())
            whitelist.push_back(pv.outputDir / "protected_plugins.json");
        SetProtectedPluginWhitelistPaths(whitelist);
        LoadProtectedPluginWhitelist();
        Identity_Initialize();

        LoadOrder& lo = GetLoadOrder();
        LoadOrderSources src;
        src.pluginsTxt = pluginsTxt;
        src.cccFile = gamePath / "Fallout4.ccc";
        lo.Build(src);

        // ---- Same routing + planning as the DLL, written nowhere -------
        SlotDescriptor slot;
        std::vector<CSVSlot> routes;
        AutoRouteSummary route = BuildAutoRouting(slot, routes, true);
        pv.dummiesInstalled = route.activeDummies;

        CompileOptions opt;
        opt.archiveBudget = pv.archiveBudget = ArchiveBudgetFromIni(iniDir);
        opt.dryRun = true;
        CompileResult plan = CompileRoutedPlugins(slot, routes, opt);

        // ---- Rows, in load order ------------------------------------------
        std::map<std::string, const CompilePlanEntry*> planBy;
        for (const auto& p : plan.plan)
            planBy[to_lower(p.plugin)] = &p;
        std::map<std::string, std::string> keptBy;
        for (const auto& k : route.kept)
            keptBy[to_lower(k.first)] = k.second;
        std::map<std::string, std::string> categoryBy;
        for (const auto& r : routes)
            for (const auto& m : r.sourceMods)
                categoryBy[to_lower(m)] = r.category;

        std::map<std::string, CSVSlot> compiledRoutes;
        for (const auto& e : lo.Entries()) {
            Row row;
            char idx[16];
            if (e.isLight)
                std::snprintf(idx, sizeof(idx), "FE:%03X", e.lightIndex);
            else
                std::snprintf(idx, sizeof(idx), "%02X", e.fileIndex);
            row.index = idx;
            row.plugin = e.name;
            row.isLight = e.isLight;
            row.isProtected = IsPluginProtected(e.name);
            const std::string key = to_lower(e.name);
            if (auto it = categoryBy.find(key); it != categoryBy.end())
                row.category = it->second;

            if (auto p = planBy.find(key); p != planBy.end()) {
                row.dummy = p->second->dummy;
                row.newRecords = p->second->newRecords;
                row.overrides = p->second->overrides;
                row.status = p->second->compiled ? Status::Compiles : Status::Stays;
                row.reason = p->second->compiled ? "compiled at launch" : p->second->reason;
                if (p->second->compiled) {
                    ++pv.compiled;
                    pv.compiledFull += e.isLight ? 0 : 1;
                    CSVSlot& cs = compiledRoutes[to_lower(row.dummy)];
                    cs.dummyPlugin = row.dummy;
                    cs.category = row.category;
                    for (const auto& d : DummySlots())
                        if (iequals(d.name, row.dummy))
                            cs.virtualID = d.virtualID;
                    cs.sourceMods.push_back(e.name);
                }
            }
            else {
                auto k = keptBy.find(key);
                row.reason = k != keptBy.end() ? k->second : "not routed";
            }

            (e.isLight ? pv.lightPlugins : pv.fullPlugins)++;
            pv.rows.push_back(std::move(row));
        }
        pv.activePlugins = lo.Entries().size();
        pv.dummiesUsed = compiledRoutes.size();
        for (auto& kv : compiledRoutes)
            pv.compiledRoutes.push_back(std::move(kv.second));
        std::sort(pv.compiledRoutes.begin(), pv.compiledRoutes.end(),
            [](const CSVSlot& a, const CSVSlot& b) { return a.virtualID < b.virtualID; });

        logf("Preview: %zu active plugins, %zu would compile into %zu dummy plugins.",
            pv.activePlugins, pv.compiled, pv.dummiesUsed);
        pv.ok = true;
        return pv;
    }

    std::string WriteRoutingFiles(const Preview& pv, bool useInGame)
    {
        if (pv.outputDir.empty())
            return "No output folder.";
        std::error_code ec;
        fs::create_directories(pv.outputDir, ec);

        // CSV, same format csvbuilder.exe always wrote.
        {
            std::ofstream csv(pv.outputDir / "loadorder_mapped_filtered_clean.csv", std::ios::binary | std::ios::trunc);
            if (!csv)
                return "Could not write " + (pv.outputDir / "loadorder_mapped_filtered_clean.csv").u8string();
            csv << "\"DummySlot\",\"Virtual_ID\",\"Category\",\"Mods\"\r\n";
            for (const auto& r : pv.compiledRoutes) {
                std::string mods;
                for (std::size_t i = 0; i < r.sourceMods.size(); ++i) {
                    std::string m = r.sourceMods[i];
                    for (std::size_t q = 0; (q = m.find('"', q)) != std::string::npos; q += 2)
                        m.insert(q, "\"");
                    mods += (i ? ", " : "") + m;
                }
                csv << "\"" << r.dummyPlugin << "\",\"" << r.virtualID << "\",\"" << r.category << "\",\"" << mods << "\"\r\n";
            }
        }

        // slot.cfg
        {
            std::ofstream cfg(pv.outputDir / "slot.cfg", std::ios::binary | std::ios::trunc);
            if (!cfg)
                return "Could not write slot.cfg";
            cfg << "# Written by the aSWMultiplexer CSV Builder\r\nfileIndex = 0xF0\r\nmodules = ";
            bool first = true;
            for (const auto& r : pv.compiledRoutes)
                for (const auto& m : r.sourceMods) {
                    cfg << (first ? "" : ",") << m;
                    first = false;
                }
            cfg << "\r\n\r\n[Aliases]\r\n";
            for (const auto& r : pv.compiledRoutes)
                for (const auto& m : r.sourceMods)
                    cfg << m << "=" << r.dummyPlugin << "\r\n";
        }

        if (useInGame && !WriteIniValue(pv.outputDir / "multiplexer.ini", "General", "bAutoRoute", "0"))
            return "Could not update multiplexer.ini";
        return {};
    }

    std::string SetProtected(const Preview& pv, const std::string& plugin, bool isProtected)
    {
        // Start from the copy the game would read (may live in another mod under MO2).
        std::set<std::string> names;
        std::map<std::string, std::string> display;
        fs::path current = ResolveDataPath(kMultiplexerRel / "protected_plugins.json");
        if (current.empty())
            current = pv.outputDir / "protected_plugins.json";
        for (const auto& n : JsonPluginNames(ReadText(current))) {
            names.insert(to_lower(n));
            display[to_lower(n)] = n;
        }
        if (isProtected) {
            names.insert(to_lower(plugin));
            display[to_lower(plugin)] = plugin;
        }
        else {
            names.erase(to_lower(plugin));
        }

        std::error_code ec;
        fs::create_directories(pv.outputDir, ec);
        std::ofstream out(pv.outputDir / "protected_plugins.json", std::ios::binary | std::ios::trunc);
        if (!out)
            return "Could not write protected_plugins.json";
        out << "{\r\n  \"_comment\": \"Plugins aSWMultiplexer never compiles or routes. Edited by the CSV Builder.\",\r\n"
            << "  \"protected\": [";
        bool first = true;
        for (const auto& n : names) {
            out << (first ? "\r\n    \"" : ",\r\n    \"") << display[n] << "\"";
            first = false;
        }
        out << (first ? "]\r\n}\r\n" : "\r\n  ]\r\n}\r\n");
        return {};
    }
}
