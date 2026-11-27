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

    namespace
    {
        // Resolve the install and point the shared core at it.
        struct Resolved
        {
            fs::path gamePath;
            fs::path outputDir;
            std::vector<fs::path> roots;
            SetupPaths paths;
        };

        bool Resolve(const Config& cfg, Resolved& r, std::string& error)
        {
            const fs::path docs = cfg.documentsFallout4;
            if (cfg.kind == InstallKind::ModOrganizer2) {
                mo2::Setup setup;
                error = mo2::Load(cfg.mo2Instance, setup);
                if (!error.empty())
                    return false;
                const std::string profile = cfg.mo2Profile.empty() ? setup.selectedProfile : cfg.mo2Profile;
                r.gamePath = setup.gamePath;
                r.roots = mo2::DataRoots(setup, profile);
                const fs::path profileDir = setup.profilesPath / fs::u8path(profile);
                r.paths.pluginsTxt = mo2::PluginsTxt(setup, profile);
                r.paths.loadorderTxt = profileDir / "loadorder.txt";
                const fs::path iniDir = mo2::ProfileIniDir(setup, profile).empty() ? docs : profileDir;
                r.paths.customIni = iniDir / "Fallout4Custom.ini";
                r.paths.baseIni = iniDir / "Fallout4.ini";
                r.paths.pluginTargetDir = setup.overwritePath;   // wins over every mod
            }
            else {
                if (cfg.gamePath.empty()) {
                    error = "Set the Fallout 4 folder.";
                    return false;
                }
                r.gamePath = cfg.gamePath;
                r.roots = { cfg.gamePath / "Data" };
                r.paths.pluginsTxt = cfg.localAppData / "Fallout4" / "plugins.txt";
                r.paths.loadorderTxt = cfg.localAppData / "Fallout4" / "loadorder.txt";
                r.paths.customIni = docs / "Fallout4Custom.ini";
                r.paths.baseIni = docs / "Fallout4.ini";
                r.paths.pluginTargetDir = cfg.gamePath / "Data";
            }
            r.paths.cccFile = r.gamePath / "Fallout4.ccc";

            std::error_code ec;
            if (!fs::is_regular_file(r.gamePath / "Data" / "Fallout4.esm", ec)) {
                error = "Fallout4.esm not found in " + (r.gamePath / "Data").u8string();
                return false;
            }
            if (!fs::is_regular_file(r.paths.pluginsTxt, ec)) {
                error = "plugins.txt not found: " + r.paths.pluginsTxt.u8string();
                return false;
            }
            r.outputDir = cfg.outputDir.empty() ? DefaultOutputDir(cfg) : cfg.outputDir;

            SetGameRootOverride(r.gamePath);
            SetDataRoots(r.roots);
            SetMultiplexerDirOverride(r.outputDir);
            ResetScannerCaches();

            // Settings the game would read (the winning copies under MO2).
            std::vector<fs::path> whitelist;
            for (const auto& rel : { kMultiplexerRel / "protected_plugins.json",
                                     kMultiplexerRel / "extern" / "Whitelist" / "protected_plugins.json" })
                if (fs::path p = ResolveDataPath(rel); !p.empty())
                    whitelist.push_back(p);
            if (whitelist.empty())
                whitelist.push_back(r.outputDir / "protected_plugins.json");
            SetProtectedPluginWhitelistPaths(whitelist);
            LoadProtectedPluginWhitelist();
            g_debugLogging = false;
            g_autoRoute = true;
            g_csvPath = (r.outputDir / "loadorder_mapped_filtered_clean.csv").u8string();
            if (fs::path ini = ResolveDataPath(kMultiplexerRel / "multiplexer.ini"); !ini.empty()) {
                bool found = false;
                const std::string v = ReadIniValue(ini, "General", "bAutoRoute", &found);
                g_autoRoute = !found || v != "0";
            }
            return true;
        }
    }

    SetupPaths ResolveSetupPaths(const Config& cfg, std::string& error)
    {
        Resolved r;
        Resolve(cfg, r, error);
        return r.paths;
    }

    SetupCheck CurrentSetupStatus(const Config& cfg, std::string& error)
    {
        Resolved r;
        if (!Resolve(cfg, r, error))
            return {};
        return CheckSetup(r.paths, true);
    }

    ApplyResult ApplySetup(const Config& cfg)
    {
        ApplyResult a;
        Resolved r;
        if (!Resolve(cfg, r, a.error))
            return a;
        a.outcome = RunSetup(r.paths, "CSV Builder", "1.3.0");
        a.ok = a.outcome.ok && a.outcome.installed;
        if (!a.ok)
            a.error = a.outcome.error.empty() ? "setup did not complete" : a.outcome.error;
        return a;
    }

    std::string RestoreOriginal(const Config& cfg)
    {
        Resolved r;
        std::string error;
        if (!Resolve(cfg, r, error))
            return error;
        return RestoreSetup(r.paths);
    }

    Preview RunPreview(const Config& cfg)
    {
        Preview pv;
        Resolved res;
        if (!Resolve(cfg, res, pv.error))
            return pv;
        pv.outputDir = res.outputDir;
        pv.pluginsTxt = res.paths.pluginsTxt;
        pv.dataRoots = res.roots;

        // Flag state (also builds the load order as arranged before setup).
        pv.setup = CheckSetup(res.paths, true);
        Identity_Initialize();

        LoadOrder& lo = GetLoadOrder();
        LoadOrderSources src;
        src.pluginsTxt = res.paths.pluginsTxt;
        src.cccFile = res.paths.cccFile;
        src.forceActive = pv.setup.state.compiledPlugins;
        lo.Build(src);

        // ---- Same routing + planning as the DLL, written nowhere -------
        SlotDescriptor slot;
        std::vector<CSVSlot> routes;
        AutoRouteSummary route = BuildAutoRouting(slot, routes, true, &pv.setup.state.assignments);
        pv.dummiesInstalled = route.activeDummies;

        CompileOptions opt = SetupCompileOptions(res.paths);
        opt.dryRun = true;
        pv.archiveBudget = opt.archiveBudget;
        CompileResult plan = CompileRoutedPlugins(slot, routes, opt);

        // ---- Rows, in load order ------------------------------------------
        std::map<std::string, const CompilePlanEntry*> planBy;
        for (const auto& p : plan.plan)
            planBy[to_lower(p.plugin)] = &p;
        std::map<std::string, std::string> keptBy;
        for (const auto& k : route.kept)
            keptBy[to_lower(k.first)] = k.second;
        const std::map<std::string, std::string>& categoryBy = route.categories;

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
                row.reason = p->second->compiled ? "compiled into its dummy plugin" : p->second->reason;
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
        for (const auto& name : pv.setup.state.compiledPlugins)
            for (const auto& r : pv.rows)
                if (iequals(r.plugin, name) && r.status != Status::Compiles)
                    pv.wouldLeave.push_back(r.plugin + ": " + r.reason);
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
