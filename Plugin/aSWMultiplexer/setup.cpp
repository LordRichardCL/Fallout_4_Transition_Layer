#include "pch.h"
#include "setup.hpp"

#include "autoroute.hpp"
#include "config.hpp"
#include "csv_loader.hpp"
#include "identity.h"
#include "loadorder.hpp"
#include "log.hpp"
#include "mapping.hpp"
#include "scanner.hpp"
#include "utils.hpp"

#include <ctime>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace
{
    const char* kSection = "Setup";
    const char* kDefaultArchiveList = "Fallout4 - Animations.ba2";   // Fallout4_Default.ini (1.10.163)
    constexpr std::size_t kArchiveListLimit = 1023;                  // the game keeps 1,023 characters

    std::string Join(const std::vector<std::string>& v, const char* sep = "|")
    {
        std::string s;
        for (std::size_t i = 0; i < v.size(); ++i)
            s += (i ? sep : "") + v[i];
        return s;
    }

    std::vector<std::string> Split(const std::string& s, char sep)
    {
        std::vector<std::string> out;
        std::stringstream ss(s);
        std::string part;
        while (std::getline(ss, part, sep)) {
            part = trim(part);
            if (!part.empty())
                out.push_back(part);
        }
        return out;
    }

    std::set<std::string> LowerSet(const std::vector<std::string>& v)
    {
        std::set<std::string> s;
        for (const auto& x : v)
            s.insert(to_lower(x));
        return s;
    }

    std::string FileHash(const fs::path& p)
    {
        std::error_code ec;
        if (!fs::is_regular_file(p, ec))
            return "missing";
        const std::string data = ReadWholeFile(p);
        std::uint64_t h = 1469598103934665603ull;
        for (unsigned char c : data) {
            h ^= c;
            h *= 1099511628211ull;
        }
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%zu:%016llX", data.size(), static_cast<unsigned long long>(h));
        return buf;
    }

    std::string Now()
    {
        std::time_t t = std::time(nullptr);
        char buf[32];
        std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        return buf;
    }

    fs::path BackupDir()
    {
        fs::path d = MultiplexerDir() / "Backup";
        std::error_code ec;
        fs::create_directories(d, ec);
        return d;
    }

    void BackupOnce(const fs::path& file, const char* name)
    {
        std::error_code ec;
        const fs::path dst = BackupDir() / name;
        if (fs::exists(dst, ec) || !fs::is_regular_file(file, ec))
            return;
        CopyFileAtomic(file, dst);
    }

    // ------------------------------------------------------------------
    // plugins.txt
    // ------------------------------------------------------------------
    struct PluginLine { std::string raw; std::string name; bool active = false; bool isEntry = false; };

    std::vector<PluginLine> ParsePlugins(const std::string& text)
    {
        std::vector<PluginLine> out;
        std::stringstream ss(text);
        std::string line;
        bool first = true;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF)
                line.erase(0, 3);
            first = false;
            PluginLine pl;
            pl.raw = line;
            const std::string t = trim(line);
            if (!t.empty() && t[0] != '#') {
                pl.isEntry = true;
                pl.active = t[0] == '*';
                pl.name = trim(pl.active ? t.substr(1) : t);
            }
            out.push_back(std::move(pl));
        }
        return out;
    }

    std::set<std::string> ActiveSet(const fs::path& pluginsTxt)
    {
        std::set<std::string> s;
        for (const auto& l : ParsePlugins(ReadWholeFile(pluginsTxt)))
            if (l.isEntry && l.active)
                s.insert(to_lower(l.name));
        return s;
    }

    // ------------------------------------------------------------------
    // Archive list
    // ------------------------------------------------------------------
    std::string EffectiveArchiveList(const SetupPaths& p, bool* inCustom = nullptr)
    {
        bool found = false;
        std::string v = ReadIniValue(p.customIni, "Archive", "sResourceArchiveList2", &found);
        if (inCustom)
            *inCustom = found;
        if (found)
            return v;
        v = ReadIniValue(p.baseIni, "Archive", "sResourceArchiveList2", &found);
        return found ? v : kDefaultArchiveList;
    }

    // The list as it was before our additions.
    std::string BaseArchiveList(const SetupPaths& p, const std::vector<std::string>& added)
    {
        const std::set<std::string> ours = LowerSet(added);
        std::vector<std::string> keep;
        for (const auto& a : Split(EffectiveArchiveList(p), ','))
            if (!ours.count(to_lower(a)))
                keep.push_back(a);
        return Join(keep, ", ");
    }

    std::size_t BudgetFor(const std::string& base)
    {
        return base.size() >= kArchiveListLimit ? 0 : kArchiveListLimit - base.size();
    }

    bool IsTextureArchive(const std::string& a)
    {
        return to_lower(a).find(" - textures") != std::string::npos;
    }

    // Is an archive limit raiser installed that works with a long list? (Renewed's findings:
    // BSA Limit Expander works; Daytripper 4's ExtendedArchiveLimit hangs with >256 of a type
    // through the list and must be off.)
    bool LimitRaiser(std::string* note = nullptr)
    {
        const fs::path plugins = fs::path("F4SE") / "Plugins";
        const bool bsale = !ResolveDataPath(plugins / "BSALimitExpander.dll").empty();
        bool dtLimit = false;
        if (!ResolveDataPath(plugins / "Daytripper4.dll").empty()) {
            dtLimit = true;   // on unless its settings say otherwise
            for (const char* ini : { "Daytripper4.ini", "Daytripper4.toml", "Daytripper.ini" }) {
                const std::string text = to_lower(ReadWholeFile(ResolveDataPath(plugins / ini)));
                const auto k = text.find("extendedarchivelimit");
                if (k == std::string::npos)
                    continue;
                const auto eq = text.find('=', k);
                const auto nl = text.find('\n', k);
                if (eq != std::string::npos && (nl == std::string::npos || eq < nl)) {
                    const std::string v = trim(text.substr(eq + 1, nl == std::string::npos ? std::string::npos : nl - eq - 1));
                    dtLimit = !(v.rfind("0", 0) == 0 || v.rfind("false", 0) == 0 || v.rfind("off", 0) == 0);
                }
            }
        }
        if (note)
            *note = bsale ? (dtLimit ? "BSA Limit Expander + Daytripper ExtendedArchiveLimit (conflict)" : "BSA Limit Expander")
                          : (dtLimit ? "Daytripper ExtendedArchiveLimit" : "none");
        return bsale && !dtLimit;
    }

    CompileOptions OptionsFor(const std::string& base)
    {
        CompileOptions opt;
        if (!g_extendArchiveList) {
            opt.archiveBudget = BudgetFor(base);
            return opt;
        }
        opt.archiveBudget = static_cast<std::size_t>(-1);
        if (!LimitRaiser()) {
            // The game's own 9 general + 9 texture archives also come through INI lists.
            std::size_t general = 9, textures = 9;
            for (const auto& a : Split(base, ','))
                (IsTextureArchive(a) ? textures : general)++;
            opt.maxGeneralArchives = general >= 255 ? 0 : 255 - general;
            opt.maxTextureArchives = textures >= 255 ? 0 : 255 - textures;
        }
        return opt;
    }

    std::string OptionsSignature(const CompileOptions& o)
    {
        return std::to_string(o.archiveBudget) + "/" + std::to_string(o.maxGeneralArchives) + "/" +
               std::to_string(o.maxTextureArchives);
    }

    // ------------------------------------------------------------------
    // Dummies
    // ------------------------------------------------------------------
    bool InstallDummy(const SetupPaths& p, const std::string& dummy, const fs::path& compiled, std::string& hash)
    {
        const fs::path target = p.pluginTargetDir / dummy;
        std::error_code ec;
        // Keep what was there before the first install (the empty dummy, or
        // nothing: under MO2 the target is the overwrite folder).
        const fs::path backup = BackupDir() / dummy;
        const fs::path marker = BackupDir() / (dummy + ".absent");
        if (!fs::exists(backup, ec) && !fs::exists(marker, ec)) {
            if (fs::is_regular_file(target, ec))
                CopyFileAtomic(target, backup);
            else
                WriteFileAtomic(marker, "did not exist before setup\r\n");
        }
        if (!CopyFileAtomic(compiled, target))
            return false;
        hash = FileHash(target);
        return true;
    }

    void RestoreDummy(const SetupPaths& p, const std::string& dummy)
    {
        const fs::path target = p.pluginTargetDir / dummy;
        const fs::path backup = BackupDir() / dummy;
        const fs::path marker = BackupDir() / (dummy + ".absent");
        std::error_code ec;
        if (fs::is_regular_file(backup, ec)) {
            CopyFileAtomic(backup, target);
            fs::remove(backup, ec);
        }
        else if (fs::exists(marker, ec)) {
            fs::remove(target, ec);   // MO2: the mod's empty copy wins again
            fs::remove(marker, ec);
        }
    }

    // ------------------------------------------------------------------
    // CSV data (routing of everything that was compiled)
    // ------------------------------------------------------------------
    void WriteCsvData(const CompileResult& r)
    {
        std::map<std::string, std::vector<std::string>> byDummy;
        for (const auto& p : r.plan)
            if (p.compiled)
                byDummy[p.dummy].push_back(p.plugin);

        std::string csv = "\"DummySlot\",\"Virtual_ID\",\"Category\",\"Mods\"\r\n";
        std::string cfg = "# Written by aSWMultiplexer setup\r\nfileIndex = 0xF0\r\nmodules = ";
        std::string aliases;
        bool first = true;
        for (const auto& d : DummySlots()) {
            auto it = byDummy.find(d.name);
            if (it == byDummy.end())
                continue;
            std::string mods;
            for (std::size_t i = 0; i < it->second.size(); ++i) {
                std::string m = it->second[i];
                for (std::size_t q = 0; (q = m.find('"', q)) != std::string::npos; q += 2)
                    m.insert(q, "\"");
                mods += (i ? ", " : "") + m;
                cfg += (first ? "" : ",") + it->second[i];
                first = false;
                aliases += it->second[i] + "=" + d.name + "\r\n";
            }
            csv += "\"" + std::string(d.name) + "\",\"" + std::to_string(d.virtualID) + "\",\"" + d.category + "\",\"" + mods + "\"\r\n";
        }
        cfg += "\r\n\r\n[Aliases]\r\n" + aliases;
        WriteFileAtomic(MultiplexerFile("loadorder_mapped_filtered_clean.csv"), csv);
        WriteFileAtomic(MultiplexerFile("slot.cfg"), cfg);
    }

    std::string UpdatedLoadorderTxt(const std::string& current, const std::string& newPluginsTxt,
                                    const std::vector<std::string>& usedDummies)
    {
        const std::set<std::string> used = LowerSet(usedDummies);
        std::string out;
        if (current.empty()) {
            // No loadorder.txt yet: every plugins.txt entry, in order.
            for (const auto& l : ParsePlugins(newPluginsTxt))
                if (l.isEntry)
                    out += l.name + "\r\n";
            return out;
        }
        for (const auto& l : ParsePlugins(current)) {
            const std::string t = trim(l.raw);
            if (!t.empty() && t[0] != '#' && used.count(to_lower(t[0] == '*' ? trim(t.substr(1)) : t)))
                continue;   // moved to the end
            out += l.raw + "\r\n";
        }
        for (const auto& d : usedDummies)
            out += d + "\r\n";
        return out;
    }
}

// ============================================================================
// State
// ============================================================================

const char* SetupNeedText(SetupNeed need)
{
    switch (need) {
    case SetupNeed::None:            return "setup is complete and up to date";
    case SetupNeed::NotDone:         return "setup has not been performed yet";
    case SetupNeed::VersionChanged:  return "setup was made by an older version and must be rebuilt";
    case SetupNeed::ModsChanged:     return "the mod list changed since setup";
    case SetupNeed::InstallReverted: return "files written by setup were changed or reverted";
    case SetupNeed::Suspended:       return "setup was undone with the CSV Builder (Restore)";
    }
    return "";
}

fs::path SetupStateFile()
{
    return MultiplexerFile("setup_state.ini");
}

SetupState LoadSetupState()
{
    SetupState s;
    const fs::path f = SetupStateFile();
    bool found = false;
    const std::string v = ReadIniValue(f, kSection, "Version", &found);
    if (!found)
        return s;
    try { s.version = std::stoi(v); } catch (...) { s.version = 0; }
    s.completed = ReadIniValue(f, kSection, "Completed") == "1";
    s.suspended = ReadIniValue(f, kSection, "Suspended") == "1";
    s.method = ReadIniValue(f, kSection, "Method");
    s.fingerprint = ReadIniValue(f, kSection, "Fingerprint");
    s.timestamp = ReadIniValue(f, kSection, "Timestamp");
    s.toolVersion = ReadIniValue(f, kSection, "ToolVersion");
    s.compiledPlugins = Split(ReadIniValue(f, kSection, "CompiledPlugins"), '|');
    s.installedDummies = Split(ReadIniValue(f, kSection, "InstalledDummies"), '|');
    s.addedArchives = Split(ReadIniValue(f, kSection, "AddedArchives"), '|');
    s.archiveRecorded = ReadIniValue(f, kSection, "ArchiveRecorded") == "1";
    s.archiveKeyWasPresent = ReadIniValue(f, kSection, "ArchiveKeyWasPresent") == "1";
    for (const auto& d : s.installedDummies)
        s.dummyHashes[d] = ReadIniValue(f, "DummyHashes", d);
    for (const auto& p : s.compiledPlugins) {
        const std::string d = ReadIniValue(f, "Assignments", p);
        if (!d.empty())
            s.assignments[to_lower(p)] = d;
    }
    s.leftCompiledSet = Split(ReadIniValue(f, kSection, "LeftCompiledSet"), '|');
    return s;
}

bool SaveSetupState(const SetupState& s)
{
    std::string out;
    out += "; aSWMultiplexer setup state. Written by the CSV Builder or by the plugin at game start.\r\n";
    out += "; Version: setup format; a newer mod version with a higher number rebuilds automatically.\r\n";
    out += "; Delete this file to make the plugin set up again at the next launch.\r\n";
    out += "[Setup]\r\n";
    out += "Version=" + std::to_string(s.version) + "\r\n";
    out += std::string("Completed=") + (s.completed ? "1" : "0") + "\r\n";
    out += std::string("Suspended=") + (s.suspended ? "1" : "0") + "\r\n";
    out += "Method=" + s.method + "\r\n";
    out += "Timestamp=" + s.timestamp + "\r\n";
    out += "ToolVersion=" + s.toolVersion + "\r\n";
    out += "Fingerprint=" + s.fingerprint + "\r\n";
    out += "CompiledPlugins=" + Join(s.compiledPlugins) + "\r\n";
    out += "InstalledDummies=" + Join(s.installedDummies) + "\r\n";
    out += "AddedArchives=" + Join(s.addedArchives) + "\r\n";
    out += std::string("ArchiveRecorded=") + (s.archiveRecorded ? "1" : "0") + "\r\n";
    out += std::string("ArchiveKeyWasPresent=") + (s.archiveKeyWasPresent ? "1" : "0") + "\r\n";
    out += "LeftCompiledSet=" + Join(s.leftCompiledSet) + "\r\n";
    out += "\r\n[Assignments]\r\n";
    for (const auto& p : s.compiledPlugins) {
        auto it = s.assignments.find(to_lower(p));
        if (it != s.assignments.end())
            out += p + "=" + it->second + "\r\n";
    }
    out += "\r\n[DummyHashes]\r\n";
    for (const auto& kv : s.dummyHashes)
        out += kv.first + "=" + kv.second + "\r\n";
    return WriteFileAtomic(SetupStateFile(), out);
}

// ============================================================================
// Check
// ============================================================================

SetupCheck CheckSetup(const SetupPaths& p, bool verify)
{
    SetupCheck c;
    c.state = LoadSetupState();
    const SetupState& s = c.state;

    if (s.suspended) { c.need = SetupNeed::Suspended; return c; }
    if (s.completed && s.version < kSetupVersion) { c.need = SetupNeed::VersionChanged; return c; }
    if (!s.completed) { c.need = SetupNeed::NotDone; return c; }
    if (!verify) { c.need = SetupNeed::None; return c; }

    // Mod list: evaluated as arranged before setup (compiled plugins count as active).
    LoadOrderSources src;
    src.pluginsTxt = p.pluginsTxt;
    src.cccFile = p.cccFile;
    src.forceActive = s.compiledPlugins;
    GetLoadOrder().Build(src);
    const std::string fp = ComputeCompileFingerprint() + "-" +
                           OptionsSignature(OptionsFor(BaseArchiveList(p, s.addedArchives)));
    if (fp != s.fingerprint) {
        c.need = SetupNeed::ModsChanged;
        return c;
    }

    // Are the files setup wrote still in place?
    const std::set<std::string> active = ActiveSet(p.pluginsTxt);
    for (const auto& name : s.compiledPlugins)
        if (active.count(to_lower(name))) {
            c.need = SetupNeed::InstallReverted;
            c.detail = name + " is enabled again in plugins.txt";
            return c;
        }
    for (const auto& d : s.installedDummies) {
        if (!active.count(to_lower(d))) {
            c.need = SetupNeed::InstallReverted;
            c.detail = d + " is not enabled in plugins.txt";
            return c;
        }
        auto h = s.dummyHashes.find(d);
        if (h == s.dummyHashes.end() || FileHash(p.pluginTargetDir / d) != h->second) {
            c.need = SetupNeed::InstallReverted;
            c.detail = d + " is not the compiled file";
            return c;
        }
    }
    if (!s.addedArchives.empty()) {
        const std::set<std::string> listed = LowerSet(Split(EffectiveArchiveList(p), ','));
        for (const auto& a : s.addedArchives)
            if (!listed.count(to_lower(a))) {
                c.need = SetupNeed::InstallReverted;
                c.detail = a + " is missing from sResourceArchiveList2";
                return c;
            }
    }
    c.need = SetupNeed::None;
    return c;
}

// ============================================================================
// plugins.txt after setup
// ============================================================================

std::string BuildSetupPluginsTxt(const std::string& current, const std::vector<std::string>& compiledNow,
                                 const std::vector<std::string>& previouslyCompiled,
                                 const std::vector<std::string>& usedDummies)
{
    const std::set<std::string> now = LowerSet(compiledNow);
    const std::set<std::string> before = LowerSet(previouslyCompiled);
    const std::set<std::string> used = LowerSet(usedDummies);

    std::string out;
    bool any = false;
    for (const auto& l : ParsePlugins(current)) {
        if (!l.isEntry) {
            if (!(l.raw.empty() && !any))   // keep comments/blank lines (but no leading blank line)
                out += l.raw + "\r\n";
            continue;
        }
        any = true;
        const std::string key = to_lower(l.name);
        if (IsDummyPlugin(l.name)) {
            if (!used.count(key))
                out += l.name + "\r\n";      // unused dummy: off
            continue;                        // used dummies go to the end
        }
        const bool wasActive = l.active || before.count(key);
        if (now.count(key))
            out += l.name + "\r\n";          // compiled: off
        else
            out += (wasActive ? "*" : "") + l.name + "\r\n";
    }
    for (const auto& d : usedDummies)
        out += "*" + d + "\r\n";
    return out;
}

// ============================================================================
// Run
// ============================================================================

SetupOutcome RunSetup(const SetupPaths& p, const std::string& method, const std::string& toolVersion)
{
    SetupOutcome o;
    const SetupState previous = LoadSetupState();

    // 1. Load order as the user arranged it.
    LoadOrderSources src;
    src.pluginsTxt = p.pluginsTxt;
    src.cccFile = p.cccFile;
    src.forceActive = previous.compiledPlugins;
    if (!GetLoadOrder().Build(src)) {
        o.error = "plugins.txt could not be read: " + p.pluginsTxt.u8string();
        return o;
    }

    const std::string archiveBase = BaseArchiveList(p, previous.addedArchives);
    const CompileOptions opt = OptionsFor(archiveBase);

    // 2. Routing (+ CSV data) and compile.
    Identity_Initialize();
    SlotDescriptor slot;
    std::vector<CSVSlot> routes;
    if (g_autoRoute) {
        o.routing = BuildAutoRouting(slot, routes, true, &previous.assignments);
    }
    else if (!load_csv_slots(g_csvPath, routes) || !load_slot_config(slot)) {
        o.error = "bAutoRoute=0 but the CSV / slot.cfg could not be read";
        return o;
    }
    o.compile = CompileRoutedPlugins(slot, routes, opt);
    if (!o.compile.ok && o.compile.outputs.empty()) {
        o.error = o.compile.error.empty() ? "compile failed" : o.compile.error;
        return o;
    }
    o.ok = true;
    if (g_autoRoute)
        WriteCsvData(o.compile);

    std::vector<std::string> usedDummies;
    for (const auto& out : o.compile.outputs)
        usedDummies.push_back(out.dummy);

    const std::string newPluginsTxt = BuildSetupPluginsTxt(ReadWholeFile(p.pluginsTxt), o.compile.compiledPlugins,
                                                           previous.compiledPlugins, usedDummies);

    // 3. Install.
    BackupOnce(p.pluginsTxt, "plugins.txt.original");
    BackupOnce(p.loadorderTxt, "loadorder.txt.original");
    BackupOnce(p.customIni, "Fallout4Custom.ini.original");

    SetupState s;
    s.version = kSetupVersion;
    s.method = method;
    s.timestamp = Now();
    s.toolVersion = toolVersion;
    s.compiledPlugins = o.compile.compiledPlugins;
    for (const auto& pe : o.compile.plan)
        if (pe.compiled)
            s.assignments[to_lower(pe.plugin)] = pe.dummy;

    // Plugins the previous setup compiled that stay now (still installed).
    {
        const std::set<std::string> now = LowerSet(o.compile.compiledPlugins);
        std::map<std::string, std::string> reasons;
        for (const auto& k : o.routing.kept)
            reasons[to_lower(k.first)] = k.second;
        for (const auto& pe : o.compile.plan)
            reasons[to_lower(pe.plugin)] = pe.reason;
        for (const auto& name : previous.compiledPlugins) {
            if (now.count(to_lower(name)) || !GetLoadOrder().Find(name))
                continue;   // still compiled, or uninstalled (its records are gone either way)
            auto r = reasons.find(to_lower(name));
            s.leftCompiledSet.push_back(name + ": " + (r != reasons.end() && !r->second.empty() ? r->second : "no longer routed"));
        }
        o.leftCompiledSet = s.leftCompiledSet;
        for (const auto& l : s.leftCompiledSet)
            logf("Setup WARNING: %s - left the compiled set; saves made with the previous setup lose its records.", l.c_str());
    }
    s.installedDummies = usedDummies;
    s.addedArchives = o.compile.archives;
    s.archiveRecorded = previous.archiveRecorded;
    s.archiveKeyWasPresent = previous.archiveKeyWasPresent;

    bool installed = true;
    std::string failure;

    for (const auto& out : o.compile.outputs) {
        std::string hash;
        if (!InstallDummy(p, out.dummy, out.file, hash)) {
            installed = false;
            failure = "could not write " + (p.pluginTargetDir / out.dummy).u8string();
            break;
        }
        s.dummyHashes[out.dummy] = hash;
    }
    const std::set<std::string> nowUsed = LowerSet(usedDummies);
    for (const auto& d : previous.installedDummies)
        if (!nowUsed.count(to_lower(d)))
            RestoreDummy(p, d);

    if (installed && !WriteFileAtomic(p.pluginsTxt, newPluginsTxt)) {
        installed = false;
        failure = "could not write " + p.pluginsTxt.u8string();
    }
    if (installed)
        WriteFileAtomic(p.loadorderTxt, UpdatedLoadorderTxt(ReadWholeFile(p.loadorderTxt), newPluginsTxt, usedDummies));

    if (installed) {
        bool inCustom = false;
        EffectiveArchiveList(p, &inCustom);
        if (!s.archiveRecorded) {
            s.archiveRecorded = true;
            s.archiveKeyWasPresent = inCustom;
        }
        std::string value = archiveBase;
        for (const auto& a : s.addedArchives)
            value += (value.empty() ? "" : ", ") + a;
        bool ok = true;
        if (s.addedArchives.empty() && !s.archiveKeyWasPresent)
            ok = RemoveIniValue(p.customIni, "Archive", "sResourceArchiveList2");
        else if (!s.addedArchives.empty() || inCustom)
            ok = WriteIniValue(p.customIni, "Archive", "sResourceArchiveList2", value);
        if (!ok) {
            installed = false;
            failure = "could not write " + p.customIni.u8string();
        }
    }

    // 4. Fingerprint of the arrangement this setup was made for.
    src.forceActive = s.compiledPlugins;
    GetLoadOrder().Build(src);
    s.fingerprint = ComputeCompileFingerprint() + "-" + OptionsSignature(opt);
    s.completed = installed;
    SaveSetupState(s);

    o.installed = installed;
    o.fullArchiveList = SetupArchiveList(p);
    if (!installed) {
        o.error = failure;
        o.servedPluginsTxt = CompiledDir() / "plugins.txt";
        WriteFileAtomic(o.servedPluginsTxt, newPluginsTxt);
        logf("Setup: install failed (%s) - this launch is served from the Compiled folder.", failure.c_str());
    }
    logf("Setup (%s): %zu plugins compiled into %zu dummy plugins, %zu archives added - %s.",
        method.c_str(), o.compile.compiledPlugins.size(), usedDummies.size(), s.addedArchives.size(),
        installed ? "installed" : "NOT installed");
    return o;
}

CompileOptions SetupCompileOptions(const SetupPaths& p)
{
    return OptionsFor(BaseArchiveList(p, LoadSetupState().addedArchives));
}

std::string SetupArchiveList(const SetupPaths& p)
{
    return EffectiveArchiveList(p);
}

// ============================================================================
// Restore
// ============================================================================

std::string RestoreSetup(const SetupPaths& p)
{
    SetupState s = LoadSetupState();
    const std::set<std::string> compiled = LowerSet(s.compiledPlugins);
    const std::set<std::string> dummies = LowerSet(s.installedDummies);

    std::string txt;
    for (const auto& l : ParsePlugins(ReadWholeFile(p.pluginsTxt))) {
        if (!l.isEntry) {
            txt += l.raw + "\r\n";
            continue;
        }
        const std::string key = to_lower(l.name);
        if (compiled.count(key))
            txt += "*" + l.name + "\r\n";
        else if (dummies.count(key))
            txt += l.name + "\r\n";
        else
            txt += l.raw + "\r\n";
    }
    if (!WriteFileAtomic(p.pluginsTxt, txt))
        return "could not write " + p.pluginsTxt.u8string();

    for (const auto& d : s.installedDummies)
        RestoreDummy(p, d);

    if (s.archiveRecorded) {
        const std::string base = BaseArchiveList(p, s.addedArchives);
        if (!s.archiveKeyWasPresent)
            RemoveIniValue(p.customIni, "Archive", "sResourceArchiveList2");
        else
            WriteIniValue(p.customIni, "Archive", "sResourceArchiveList2", base);
    }

    SetupState r;
    r.version = kSetupVersion;
    r.suspended = true;
    r.method = "Restored";
    r.timestamp = Now();
    SaveSetupState(r);
    logf("Setup restored: %zu plugins re-enabled, %zu dummy plugins restored.", s.compiledPlugins.size(), s.installedDummies.size());
    return {};
}
