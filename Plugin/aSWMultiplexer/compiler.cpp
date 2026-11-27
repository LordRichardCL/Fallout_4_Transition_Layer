#include "pch.h"
#include "compiler.hpp"

#include "autoroute.hpp"
#include "config.hpp"
#include "identity.h"
#include "loadorder.hpp"
#include "log.hpp"
#include "scanner.hpp"
#include "utils.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace
{
    // Bump when the output format or the eligibility rules change, so cached
    // builds from an older DLL are not reused.
    constexpr int kCompilerFormatVersion = 1;

    constexpr std::uint32_t fourcc(const char (&s)[5])
    {
        return std::uint32_t(std::uint8_t(s[0])) | (std::uint32_t(std::uint8_t(s[1])) << 8) |
               (std::uint32_t(std::uint8_t(s[2])) << 16) | (std::uint32_t(std::uint8_t(s[3])) << 24);
    }

    constexpr std::uint32_t kKYWD = fourcc("KYWD");
    constexpr std::uint32_t kARMO = fourcc("ARMO");
    constexpr std::uint32_t kWEAP = fourcc("WEAP");
    constexpr std::uint32_t kLVLI = fourcc("LVLI");
    constexpr std::uint32_t kXXXX = fourcc("XXXX");
    constexpr std::uint32_t kEDID = fourcc("EDID");

    // Top-level group order of Fallout4.esm for the types we write.
    const std::uint32_t kGroupOrder[] = { kKYWD, kARMO, kWEAP, kLVLI };

    std::uint32_t rd32(const std::uint8_t* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
    std::uint16_t rd16(const std::uint8_t* p) { std::uint16_t v; std::memcpy(&v, p, 2); return v; }
    void wr32(std::uint8_t* p, std::uint32_t v) { std::memcpy(p, &v, 4); }

    struct Out
    {
        std::vector<std::uint8_t> b;
        void u8(std::uint8_t v) { b.push_back(v); }
        void u16(std::uint16_t v) { b.insert(b.end(), reinterpret_cast<std::uint8_t*>(&v), reinterpret_cast<std::uint8_t*>(&v) + 2); }
        void u32(std::uint32_t v) { b.insert(b.end(), reinterpret_cast<std::uint8_t*>(&v), reinterpret_cast<std::uint8_t*>(&v) + 4); }
        void bytes(const void* p, std::size_t n) { auto* c = static_cast<const std::uint8_t*>(p); b.insert(b.end(), c, c + n); }
        void sub(std::uint32_t sig, const void* p, std::size_t n) { u32(sig); u16(static_cast<std::uint16_t>(n)); bytes(p, n); }
    };

    // ========================================================================
    // Record definitions: where the FormIDs are.
    //
    // Ported from Multiplexer Renewed's RecordDefinitions (Fallout 4 1.10.163,
    // form version 131), limited to the four record types this framework
    // multiplexes. A subrecord that is not listed makes the plugin
    // ineligible instead of being copied with unknown references.
    // ========================================================================

    enum class FK { NoRefs, FormId, FormIdArray, Struct, StructArray, ObjectTemplate, Reject };

    struct FieldRule
    {
        FK kind = FK::NoRefs;
        std::vector<std::uint16_t> offsets;
        std::uint16_t stride = 0;
        std::uint16_t requiredSize = 0;
        const char* why = nullptr;   // for Reject
    };

    using RuleMap = std::unordered_map<std::uint32_t, FieldRule>;

    FieldRule rule(FK kind) { FieldRule r; r.kind = kind; return r; }
    FieldRule noRefs() { return rule(FK::NoRefs); }
    FieldRule formId() { FieldRule r = rule(FK::FormId); r.requiredSize = 4; return r; }
    FieldRule formIdArray() { return rule(FK::FormIdArray); }
    FieldRule structAt(std::vector<std::uint16_t> o, std::uint16_t req = 0) { FieldRule r = rule(FK::Struct); r.offsets = std::move(o); r.requiredSize = req; return r; }
    FieldRule structArray(std::uint16_t stride, std::vector<std::uint16_t> o) { FieldRule r = rule(FK::StructArray); r.stride = stride; r.offsets = std::move(o); return r; }
    FieldRule reject(const char* why) { FieldRule r = rule(FK::Reject); r.why = why; return r; }

    std::uint32_t S(const char* s) { return std::uint32_t(std::uint8_t(s[0])) | (std::uint32_t(std::uint8_t(s[1])) << 8) | (std::uint32_t(std::uint8_t(s[2])) << 16) | (std::uint32_t(std::uint8_t(s[3])) << 24); }

    const RuleMap& CommonRules()
    {
        static const RuleMap rules = [] {
            RuleMap c;
            for (const char* m : { "EDID", "FULL", "DESC", "OBND", "XALG", "KSIZ", "MODL", "MOD2", "MOD3", "MOD4", "MOD5",
                                   "DMDL", "ICON", "MICO", "ICO2", "MIC2", "MODT", "MO2T", "MO3T", "MO4T", "MO5T", "DMDT",
                                   "MODC", "MO2C", "MO3C", "MO4C", "MO5C", "DMDC", "MODF", "MO2F", "MO3F", "MO4F", "MO5F",
                                   "EFIT", "EAMT", "CITC", "DEST", "DSTA", "DSTF", "OBTE", "OBTF", "STOP", "FLTR", "ATTX",
                                   "CIS1", "CIS2" })
                c[S(m)] = noRefs();
            for (const char* m : { "PTRN", "MODS", "MO2S", "MO3S", "MO4S", "MO5S", "DMDS", "YNAM", "ZNAM", "ETYP", "BIDS",
                                   "BAMT", "EITM", "INRD", "FIMD", "EFID", "CUSD", "STCP" })
                c[S(m)] = formId();
            c[S("KWDA")] = formIdArray();
            c[S("APPR")] = formIdArray();
            c[S("DSTD")] = structAt({ 8, 12 }, 20);
            c[S("DAMC")] = structArray(8, { 0 });
            c[S("DAMA")] = structArray(8, { 0 });
            c[S("PRPS")] = structArray(8, { 0 });
            c[S("OBTS")] = rule(FK::ObjectTemplate);
            c[S("VMAD")] = reject("has scripts (VMAD)");
            c[S("CTDA")] = reject("has conditions (CTDA)");
            return c;
        }();
        return rules;
    }

    const RuleMap& TypeRules(std::uint32_t type)
    {
        static const RuleMap weap = [] {
            RuleMap r;
            r[S("DNAM")] = structAt({ 0, 40, 44, 73, 77, 81, 85, 89, 93, 97, 101 });
            r[S("MASE")] = noRefs();
            r[S("CRDT")] = structAt({ 8 });
            r[S("FNAM")] = structAt({ 29 });
            r[S("INAM")] = formId();
            r[S("WAMD")] = formId();
            r[S("WZMD")] = formId();
            r[S("CNAM")] = formId();
            r[S("LNAM")] = formId();
            r[S("NNAM")] = noRefs();
            return r;
        }();
        static const RuleMap armo = [] {
            RuleMap r;
            r[S("MODL")] = formId();   // armature inside the INDX/MODL list
            r[S("INDX")] = noRefs();
            r[S("BOD2")] = noRefs();
            r[S("RNAM")] = formId();
            r[S("DATA")] = noRefs();
            r[S("FNAM")] = noRefs();
            r[S("TNAM")] = formId();
            r[S("BMCT")] = noRefs();
            return r;
        }();
        static const RuleMap kywd = [] {
            RuleMap r;
            r[S("CNAM")] = noRefs();
            r[S("DNAM")] = noRefs();
            r[S("TNAM")] = noRefs();
            r[S("DATA")] = formId();
            r[S("NNAM")] = noRefs();
            return r;
        }();
        static const RuleMap lvli = [] {
            RuleMap r;
            r[S("LVLD")] = noRefs();
            r[S("LVLM")] = noRefs();
            r[S("LVLF")] = noRefs();
            r[S("LLCT")] = noRefs();
            r[S("LVLG")] = formId();
            r[S("LVLO")] = structAt({ 4 }, 12);
            r[S("COED")] = reject("has leveled-list owner data (COED)");
            r[S("LLKC")] = structArray(8, { 0 });
            r[S("LVSG")] = formId();
            r[S("ONAM")] = noRefs();
            return r;
        }();
        static const RuleMap none;
        switch (type) {
        case kWEAP: return weap;
        case kARMO: return armo;
        case kKYWD: return kywd;
        case kLVLI: return lvli;
        default:    return none;
        }
    }

    // Object template (OBTS): keywords, includes (OMOD @0, 7 bytes each) and
    // properties (24 bytes; a FormID at +12 for value types 4 and 6).
    bool DecodeObjectTemplate(const std::uint8_t* d, std::size_t size, std::size_t base, std::vector<std::uint32_t>& slots)
    {
        if (size < 16)
            return false;
        const std::uint32_t includeCount = rd32(d);
        const std::uint32_t propertyCount = rd32(d + 4);
        const std::uint8_t keywordCount = d[15];
        const std::uint64_t expected = 16ull + keywordCount * 4ull + 2 + includeCount * 7ull + propertyCount * 24ull;
        if (expected != size)
            return false;

        std::size_t o = 16;
        for (std::uint8_t k = 0; k < keywordCount; ++k, o += 4)
            slots.push_back(static_cast<std::uint32_t>(base + o));
        o += 2;
        for (std::uint32_t k = 0; k < includeCount; ++k, o += 7)
            slots.push_back(static_cast<std::uint32_t>(base + o));
        for (std::uint32_t k = 0; k < propertyCount; ++k, o += 24) {
            const std::uint8_t valueType = d[o];
            if (valueType == 4 || valueType == 6)
                slots.push_back(static_cast<std::uint32_t>(base + o + 12));
        }
        return true;
    }

    // Collect byte offsets (within the record data) of every FormID. Returns
    // an empty string on success, otherwise why the record cannot be compiled.
    std::string CollectFormIDSlots(std::uint32_t type, const std::vector<std::uint8_t>& data, std::vector<std::uint32_t>& slots)
    {
        const RuleMap& typeRules = TypeRules(type);
        const RuleMap& common = CommonRules();

        std::size_t offset = 0;
        std::uint32_t pendingLarge = 0;
        while (offset + 6 <= data.size()) {
            const std::uint32_t sig = rd32(&data[offset]);
            std::size_t size = rd16(&data[offset + 4]);
            offset += 6;
            if (pendingLarge) {
                size = pendingLarge;
                pendingLarge = 0;
            }
            if (offset + size > data.size())
                return "truncated subrecord " + FourCCToString(sig);

            const std::uint8_t* d = data.data() + offset;
            const std::size_t base = offset;
            offset += size;

            if (sig == kXXXX) {
                if (size >= 4)
                    pendingLarge = rd32(d);
                continue;
            }

            const FieldRule* rule = nullptr;
            auto it = typeRules.find(sig);
            if (it != typeRules.end())
                rule = &it->second;
            else if ((it = common.find(sig)) != common.end())
                rule = &it->second;
            if (!rule)
                return "unknown subrecord " + FourCCToString(sig) + " in " + FourCCToString(type);

            switch (rule->kind) {
            case FK::NoRefs:
                break;
            case FK::Reject:
                return rule->why;
            case FK::FormId:
                if (size != 4)
                    return "unexpected size of " + FourCCToString(sig);
                slots.push_back(static_cast<std::uint32_t>(base));
                break;
            case FK::FormIdArray:
                if (size % 4)
                    return "unexpected size of " + FourCCToString(sig);
                for (std::size_t o = 0; o < size; o += 4)
                    slots.push_back(static_cast<std::uint32_t>(base + o));
                break;
            case FK::Struct:
                if (rule->requiredSize && size != rule->requiredSize)
                    return "unexpected size of " + FourCCToString(sig);
                for (std::uint16_t o : rule->offsets)
                    if (o + 4u <= size)
                        slots.push_back(static_cast<std::uint32_t>(base + o));
                break;
            case FK::StructArray:
                if (!rule->stride || size % rule->stride)
                    return "unexpected size of " + FourCCToString(sig);
                for (std::size_t e = 0; e < size; e += rule->stride)
                    for (std::uint16_t o : rule->offsets)
                        slots.push_back(static_cast<std::uint32_t>(base + e + o));
                break;
            case FK::ObjectTemplate:
                if (!DecodeObjectTemplate(d, size, base, slots))
                    return "object template (OBTS) not decodable";
                break;
            }
        }
        if (offset != data.size())
            return "trailing bytes after subrecords";
        return {};
    }

    std::string EditorID(const RawRecord& r)
    {
        return r.payload.editorName.empty() ? FourCCToString(r.type) : r.payload.editorName;
    }

    // ------------------------------------------------------------------------
    // MCM configs that name a plugin (Data\\MCM\\Config\\<mod>\\config.json)
    // ------------------------------------------------------------------------
    std::string& McmText()
    {
        static std::string text;
        return text;
    }

    void LoadMcmText()
    {
        std::string all;
        for (const auto& root : DataRoots()) {
            std::error_code ec;
            for (fs::directory_iterator it(root / "MCM" / "Config", fs::directory_options::skip_permission_denied, ec), end;
                 !ec && it != end; it.increment(ec))
            {
                std::ifstream in(it->path() / "config.json", std::ios::binary);
                if (!in)
                    continue;
                std::stringstream ss;
                ss << in.rdbuf();
                all += to_lower(ss.str());
                all.push_back('\n');
            }
        }
        McmText() = std::move(all);
    }

    // ------------------------------------------------------------------------
    // Header-only scan of the four groups (who else touches a FormID)
    // ------------------------------------------------------------------------
    template <class Fn>
    void ScanGroupHeaders(const fs::path& path, Fn&& onRecord)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return;
        std::uint8_t h[24];
        if (!in.read(reinterpret_cast<char*>(h), 24) || rd32(h) != S("TES4"))
            return;
        in.seekg(rd32(h + 4), std::ios::cur);

        while (in.read(reinterpret_cast<char*>(h), 24)) {
            const std::uint32_t size = rd32(h + 4);
            if (rd32(h) != S("GRUP")) {
                in.seekg(size, std::ios::cur);
                continue;
            }
            if (size < 24)
                return;
            const std::uint32_t label = rd32(h + 8);
            const std::uint32_t gtype = rd32(h + 12);
            const std::streampos end = in.tellg() + std::streamoff(size - 24);
            if (gtype != 0 || (label != kKYWD && label != kARMO && label != kWEAP && label != kLVLI)) {
                in.seekg(end);
                continue;
            }
            while (in.tellg() < end && in.read(reinterpret_cast<char*>(h), 24)) {
                if (rd32(h) == S("GRUP")) {
                    if (rd32(h + 4) < 24) return;
                    in.seekg(rd32(h + 4) - 24, std::ios::cur);
                    continue;
                }
                onRecord(rd32(h + 12));
                in.seekg(rd32(h + 4), std::ios::cur);
            }
            in.seekg(end);
        }
    }

    // ------------------------------------------------------------------------
    // FNV-1a
    // ------------------------------------------------------------------------
    std::uint64_t Fnv(const std::string& s, std::uint64_t h = 1469598103934665603ull)
    {
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ull;
        }
        return h;
    }

    std::string Hex(std::uint64_t v, int width)
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%0*llX", width, static_cast<unsigned long long>(v));
        return buf;
    }

    std::string FileStamp(const fs::path& p)
    {
        std::error_code ec;
        const auto size = fs::file_size(p, ec);
        if (ec)
            return "missing";
        const auto time = fs::last_write_time(p, ec).time_since_epoch().count();
        return std::to_string(size) + "@" + std::to_string(static_cast<long long>(time));
    }
}

// ============================================================================
// Public helpers
// ============================================================================

fs::path CompiledDir()
{
    fs::path dir = MultiplexerDir() / "Compiled";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::string CheckCompileEligibility(const ModuleDescriptor& m)
{
    if (m.headerFlags & kTES4Flag_Localized)
        return "localized plugin (its text lives in Strings files named after it)";
    if (m.containsWorldspace)
        return "contains worldspace records";
    if (!m.otherGroups.empty()) {
        std::string s = "contains ";
        for (std::size_t i = 0; i < m.otherGroups.size() && i < 4; ++i)
            s += (i ? "/" : "") + FourCCToString(m.otherGroups[i]);
        return s + " records (only KYWD/ARMO/WEAP/LVLI can be compiled)";
    }

    std::vector<std::uint32_t> slots;
    for (const auto& r : m.records) {
        slots.clear();
        std::string why = CollectFormIDSlots(r.type, r.data, slots);
        if (!why.empty())
            return why + " (" + EditorID(r) + ")";
        for (std::uint32_t o : slots) {
            const std::uint32_t id = rd32(&r.data[o]);
            if (id != 0 && (id >> 24) > m.masters.size())
                return "references an invalid master index (" + EditorID(r) + ")";
        }
    }

    if (!McmText().empty() && McmText().find(to_lower(m.name)) != std::string::npos)
        return "named in an MCM config (Data\\MCM\\Config)";

    return {};
}

// ============================================================================
// Compile
// ============================================================================

namespace
{
    struct Key
    {
        std::size_t owner;      // index into LoadOrder entries
        std::uint32_t local;
        bool operator<(const Key& o) const { return owner != o.owner ? owner < o.owner : local < o.local; }
        bool operator==(const Key& o) const { return owner == o.owner && local == o.local; }
    };

    struct Version
    {
        ModuleDescriptor* module;
        const RawRecord* record;
        std::size_t position;
        std::vector<std::uint32_t> slots;
    };

    struct Candidate
    {
        ModuleDescriptor* module = nullptr;
        std::size_t position = 0;
        std::string dummy;
        int dummyOrder = 0;
        bool routed = true;
        std::string reason;
        std::vector<std::string> archives;
        std::set<Key> referencedOwnerKeys;   // FormIDs referenced (all slots)
        std::set<Key> touchedKeys;           // record FormIDs (new + overrides)
    };

    // Compiled dummies load at the end, keywords first and leveled lists
    // last, because references mostly point LVLI -> WEAP/ARMO -> KYWD.
    int DummyOrder(const std::string& dummy)
    {
        static const char* cats[] = { "Keywords", "Armor", "Weapons", "LeveledLists" };
        const auto& slots = DummySlots();
        for (int c = 0; c < 4; ++c) {
            int n = 0;
            for (const auto& d : slots) {
                if (std::strcmp(d.category, cats[c]) != 0)
                    continue;
                if (iequals(dummy, d.name))
                    return c * 100 + n;
                ++n;
            }
        }
        return 1000;
    }

    std::uint32_t LocalOf(const LoadOrderEntry& owner, std::uint32_t id)
    {
        return owner.isLight ? (id & 0x0FFFu) : (id & 0x00FFFFFFu);
    }

    bool ResolveKey(const LoadOrder& lo, const ModuleDescriptor& m, std::uint32_t fileFormID, Key& out)
    {
        const std::uint32_t hi = fileFormID >> 24;
        const std::string& ownerName = hi < m.masters.size() ? m.masters[hi] : m.name;
        const LoadOrderEntry* e = lo.Find(ownerName);
        if (!e)
            return false;
        out.owner = static_cast<std::size_t>(e - lo.Entries().data());
        out.local = LocalOf(*e, fileFormID);
        return true;
    }

    std::vector<std::string> MainArchives(const std::string& plugin)
    {
        std::vector<std::string> out;
        const std::string stem = to_lower(fs::path(plugin).stem().string());
        for (const auto& path : discover_ba2s(plugin)) {
            const std::string file = fs::path(path).filename().string();
            const std::string lower = to_lower(file);
            if (lower == stem + " - main.ba2" || lower == stem + " - textures.ba2")
                out.push_back(file);
        }
        return out;
    }

    // FormMap.tsv: stable FormIDs across builds (Renewed ground rule 5).
    struct FormMap
    {
        std::map<std::pair<std::string, std::uint32_t>, std::pair<std::string, std::uint32_t>> entries;
        std::map<std::string, std::set<std::uint32_t>> used;   // dummy(lower) -> locals

        void Load(const fs::path& p)
        {
            std::ifstream in(p);
            std::string line;
            while (std::getline(in, line)) {
                if (line.empty() || line[0] == '#')
                    continue;
                std::stringstream ss(line);
                std::string plugin, local, dummy, newLocal;
                if (!std::getline(ss, plugin, '\t') || !std::getline(ss, local, '\t') ||
                    !std::getline(ss, dummy, '\t') || !std::getline(ss, newLocal, '\t'))
                    continue;
                try {
                    const std::uint32_t l = static_cast<std::uint32_t>(std::stoul(local, nullptr, 16));
                    const std::uint32_t n = static_cast<std::uint32_t>(std::stoul(trim(newLocal), nullptr, 16));
                    entries[{ to_lower(plugin), l }] = { dummy, n };
                    used[to_lower(dummy)].insert(n);
                }
                catch (...) {
                }
            }
        }

        std::uint32_t Assign(const std::string& plugin, std::uint32_t local, const std::string& dummy)
        {
            auto key = std::make_pair(to_lower(plugin), local);
            auto it = entries.find(key);
            if (it != entries.end() && iequals(it->second.first, dummy))
                return it->second.second;

            auto& set = used[to_lower(dummy)];
            std::uint32_t next = set.empty() ? 0x800u : std::max(0x800u, *set.rbegin() + 1);
            set.insert(next);
            entries[key] = { dummy, next };
            return next;
        }

        void Save(const fs::path& p) const
        {
            std::ofstream out(p, std::ios::trunc);
            out << "# aSWMultiplexer FormID map: source plugin, source FormID (local), dummy plugin, compiled FormID (local).\n"
                << "# Keeps compiled FormIDs stable between launches. Deleting it renumbers compiled records (breaks saves).\n";
            for (const auto& kv : entries)
                out << kv.first.first << '\t' << Hex(kv.first.second, 6) << '\t' << kv.second.first << '\t'
                    << Hex(kv.second.second, 6) << '\n';
        }
    };

    void WriteGroup(Out& file, std::uint32_t label, const std::vector<std::uint8_t>& content)
    {
        file.u32(S("GRUP"));
        file.u32(static_cast<std::uint32_t>(content.size() + 24));
        file.u32(label);
        file.u32(0);        // top-level group
        file.u32(0);        // stamp + unknown
        file.u16(131);      // version
        file.u16(0);
        file.bytes(content.data(), content.size());
    }
}

CompileResult CompileRoutedPlugins(SlotDescriptor& slot, const std::vector<CSVSlot>& routes, const CompileOptions& options)
{
    CompileResult result;
    const LoadOrder& lo = GetLoadOrder();
    const auto& entries = lo.Entries();

    auto positionOf = [&](const std::string& name) -> std::size_t {
        const LoadOrderEntry* e = lo.Find(name);
        return e ? static_cast<std::size_t>(e - entries.data()) : static_cast<std::size_t>(-1);
    };

    LoadMcmText();

    // ------------------------------------------------------------------
    // 1. Candidates + static eligibility
    // ------------------------------------------------------------------
    std::vector<Candidate> cands;
    for (auto& m : slot.modules) {
        const CSVSlot* route = find_csv_slot_for_plugin(routes, m.name);
        if (!route)
            continue;

        Candidate c;
        c.module = &m;
        c.position = positionOf(m.name);
        c.dummy = route->dummyPlugin;
        c.dummyOrder = DummyOrder(c.dummy);
        c.archives = MainArchives(m.name);

        if (c.position == static_cast<std::size_t>(-1)) {
            c.routed = false;
            c.reason = "not active in the load order";
        }
        else {
            if (!m.headerScanned)
                scan_plugin_metadata(m.name, m);
            if (!m.recordsScanned)
                scan_plugin_records(m.name, m);
            if (m.containsWorldspace) {
                c.routed = false;
                c.reason = "contains worldspace records";
            }
        }

        if (c.routed && (IsPluginProtected(m.name) || IsSystemDependentCall(m.name.c_str()))) {
            c.routed = false;
            c.reason = "protected, or referenced by an F4SE DLL";
        }
        if (c.routed) {
            c.reason = CheckCompileEligibility(m);
            c.routed = c.reason.empty();
        }

        // Keys this module touches / references.
        if (c.routed) {
            std::vector<std::uint32_t> slots;
            for (const auto& r : m.records) {
                Key k;
                if (!ResolveKey(lo, m, r.fileFormID, k)) {
                    c.routed = false;
                    c.reason = "a master is not active in the load order";
                    break;
                }
                c.touchedKeys.insert(k);
                slots.clear();
                CollectFormIDSlots(r.type, r.data, slots);
                for (std::uint32_t o : slots) {
                    const std::uint32_t id = rd32(&r.data[o]);
                    if (id == 0)
                        continue;
                    if (ResolveKey(lo, m, id, k))
                        c.referencedOwnerKeys.insert(k);
                }
            }
        }
        cands.push_back(std::move(c));
    }

    std::unordered_map<std::string, Candidate*> byName;
    for (auto& c : cands)
        byName[to_lower(c.module->name)] = &c;
    auto routedByIndex = [&](std::size_t idx) -> Candidate* {
        auto it = byName.find(to_lower(entries[idx].name));
        return it != byName.end() && it->second->routed ? it->second : nullptr;
    };

    // Who else (any active plugin) touches the FormIDs routed overrides touch.
    std::map<Key, std::vector<std::size_t>> touchers;   // key -> positions of all plugins with that record
    {
        std::set<Key> wanted;
        for (const auto& c : cands)
            if (c.routed)
                for (const auto& k : c.touchedKeys)
                    wanted.insert(k);

        if (!wanted.empty()) {
            for (std::size_t i = 0; i < entries.size(); ++i) {
                const LoadOrderEntry& e = entries[i];
                ModuleDescriptor tmp;
                tmp.name = e.name;
                tmp.masters = e.masters;
                ScanGroupHeaders(find_plugin_path(e.name), [&](std::uint32_t fid) {
                    Key k;
                    if (ResolveKey(lo, tmp, fid, k) && k.owner != i && wanted.count(k))
                        touchers[k].push_back(i);
                });
            }
        }
    }

    // ------------------------------------------------------------------
    // 2. Fixpoint: unroute until every rule holds
    // ------------------------------------------------------------------
    auto unroute = [&](Candidate& c, const std::string& why) {
        if (!c.routed)
            return false;
        c.routed = false;
        c.reason = why;
        return true;
    };

    for (bool changed = true; changed;) {
        changed = false;

        // Ground rule 2: a plugin that stays keeps its masters.
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (routedByIndex(i) || IsDummyPlugin(entries[i].name))
                continue;
            for (const auto& master : entries[i].masters) {
                auto it = byName.find(to_lower(master));
                if (it != byName.end() && it->second->routed)
                    changed |= unroute(*it->second, "is a master of " + entries[i].name + ", which stays in the load order");
            }
        }

        // Overrides of records owned by plugins that stay.
        for (const auto& kv : touchers) {
            const Key& k = kv.first;
            std::size_t lastRetained = 0;
            bool anyRetained = false;
            std::string retainedName;
            std::vector<Candidate*> routedHere;
            for (std::size_t pos : kv.second) {
                if (Candidate* c = routedByIndex(pos))
                    routedHere.push_back(c);
                else if (!IsDummyPlugin(entries[pos].name) && (!anyRetained || pos > lastRetained)) {
                    lastRetained = pos;
                    anyRetained = true;
                    retainedName = entries[pos].name;
                }
            }
            // All routed versions of a record owned by a plugin that stays
            // must land in one dummy (a record owned by a compiled plugin is
            // folded into its owner's dummy instead).
            if (!routedByIndex(k.owner))
            for (std::size_t a = 1; a < routedHere.size(); ++a)
                if (!iequals(routedHere[a]->dummy, routedHere[0]->dummy))
                    changed |= unroute(*routedHere[a], "overrides the same record as " + routedHere[0]->module->name +
                                                       ", which goes to another dummy plugin");
            // Moving them to the end must not beat a later override that stays.
            if (anyRetained)
                for (Candidate* c : routedHere)
                    if (c->position < lastRetained)
                        changed |= unroute(*c, "compiling it would make its override win over " + retainedName);
        }

        // Dummy order: a compiled record may only reference dummies that load
        // before the dummy it is written to (or that same dummy).
        for (auto& c : cands) {
            if (!c.routed)
                continue;
            std::vector<std::uint32_t> slots;
            for (const auto& r : c.module->records) {
                Key self;
                if (!ResolveKey(lo, *c.module, r.fileFormID, self))
                    continue;
                const Candidate* emitOwner = routedByIndex(self.owner);
                const int emitOrder = emitOwner ? emitOwner->dummyOrder : c.dummyOrder;
                slots.clear();
                CollectFormIDSlots(r.type, r.data, slots);
                const Candidate* bad = nullptr;
                for (std::uint32_t o : slots) {
                    const std::uint32_t id = rd32(&r.data[o]);
                    Key k;
                    if (!id || !ResolveKey(lo, *c.module, id, k))
                        continue;
                    const Candidate* owner = routedByIndex(k.owner);
                    if (owner && owner->dummyOrder > emitOrder) {
                        bad = owner;
                        break;
                    }
                }
                if (bad) {
                    changed |= unroute(c, "references " + bad->module->name + ", compiled into a later dummy plugin");
                    break;
                }
            }
        }

        // Archive list budget.
        std::size_t needed = 0;
        for (const auto& c : cands)
            if (c.routed)
                for (const auto& a : c.archives)
                    needed += a.size() + 2;
        if (needed > options.archiveBudget) {
            for (auto it = cands.rbegin(); it != cands.rend() && needed > options.archiveBudget; ++it) {
                if (!it->routed || it->archives.empty())
                    continue;
                for (const auto& a : it->archives)
                    needed -= a.size() + 2;
                changed |= unroute(*it, "its archives do not fit in the game's archive list (1,023 characters)");
            }
        }
    }

    // ------------------------------------------------------------------
    // 3. Emission plan: final version of every key, and where it goes
    // ------------------------------------------------------------------
    struct Emit { std::string dummy; Version version; bool owned; std::uint32_t newLocal = 0; };
    std::map<Key, Emit> emits;

    for (auto& c : cands) {
        if (!c.routed)
            continue;
        for (const auto& r : c.module->records) {
            Key k;
            ResolveKey(lo, *c.module, r.fileFormID, k);
            Version v{ c.module, &r, c.position, {} };
            CollectFormIDSlots(r.type, r.data, v.slots);

            Candidate* owner = routedByIndex(k.owner);
            const bool owned = owner != nullptr;
            const std::string dummy = owned ? owner->dummy : c.dummy;

            auto it = emits.find(k);
            if (it == emits.end())
                emits.emplace(k, Emit{ dummy, std::move(v), owned });
            else if (c.position > it->second.version.position)
                it->second.version = std::move(v);  // later plugin wins (fold)
        }
    }

    if (options.dryRun) {
        for (auto& c : cands) {
            CompilePlanEntry p;
            p.plugin = c.module->name;
            p.dummy = c.dummy;
            p.compiled = c.routed;
            p.reason = c.reason;
            p.archives = c.archives;
            for (const auto& r : c.module->records)
                (r.isOwned ? p.newRecords : p.overrides)++;
            result.plan.push_back(std::move(p));
            if (c.routed) {
                result.compiledPlugins.push_back(c.module->name);
                for (const auto& a : c.archives)
                    result.archives.push_back(a);
            }
        }
        std::set<std::string> used;
        for (const auto& kv : emits)
            if (used.insert(to_lower(kv.second.dummy)).second) {
                CompiledOutput o;
                o.dummy = kv.second.dummy;
                result.outputs.push_back(o);
            }
        for (const auto& kv : emits)
            for (auto& o : result.outputs)
                if (iequals(o.dummy, kv.second.dummy))
                    ++o.records;
        for (auto& o : result.outputs)
            for (const auto& c : cands)
                if (c.routed && iequals(c.dummy, o.dummy))
                    o.sources.push_back(c.module->name);
        result.ok = true;
        return result;
    }

    // Stable FormIDs.
    FormMap formMap;
    formMap.Load(MultiplexerFile("FormMap.tsv"));
    for (auto& kv : emits)
        if (kv.second.owned)
            kv.second.newLocal = formMap.Assign(entries[kv.first.owner].name, kv.first.local, kv.second.dummy);

    // ------------------------------------------------------------------
    // 4. Write each dummy plugin
    // ------------------------------------------------------------------
    std::map<std::string, std::vector<const std::pair<const Key, Emit>*>> perDummy;
    for (const auto& kv : emits)
        perDummy[kv.second.dummy].push_back(&kv);

    std::vector<std::string> dummyNames;
    for (const auto& kv : perDummy)
        dummyNames.push_back(kv.first);
    std::sort(dummyNames.begin(), dummyNames.end(),
        [](const std::string& a, const std::string& b) { return DummyOrder(a) < DummyOrder(b); });

    for (const std::string& dummy : dummyNames) {
        const auto& recs = perDummy[dummy];

        // Master list: owners of override records and of every referenced
        // record that is not emitted here.
        std::set<std::string> masterSet;   // names
        auto ownerDummyOrName = [&](const Key& k) -> std::string {
            auto it = emits.find(k);
            if (it != emits.end() && it->second.owned)
                return it->second.dummy;
            return entries[k.owner].name;
        };
        for (const auto* e : recs) {
            const Version& v = e->second.version;
            if (!e->second.owned)
                masterSet.insert(entries[e->first.owner].name);
            for (std::uint32_t o : v.slots) {
                const std::uint32_t id = rd32(&v.record->data[o]);
                Key k;
                if (id && ResolveKey(lo, *v.module, id, k)) {
                    std::string m = ownerDummyOrName(k);
                    if (!iequals(m, dummy))
                        masterSet.insert(m);
                }
            }
        }

        std::vector<std::string> masters(masterSet.begin(), masterSet.end());
        std::sort(masters.begin(), masters.end(), [&](const std::string& a, const std::string& b) {
            const bool da = IsDummyPlugin(a), db = IsDummyPlugin(b);
            if (da != db) return !da;
            if (da) return DummyOrder(a) < DummyOrder(b);
            return positionOf(a) < positionOf(b);
        });
        if (masters.size() > 254) {
            result.error = dummy + " would need more than 254 masters";
            logf("Compiler: %s", result.error.c_str());
            continue;
        }
        std::unordered_map<std::string, std::uint32_t> masterIndex;
        for (std::size_t i = 0; i < masters.size(); ++i)
            masterIndex[to_lower(masters[i])] = static_cast<std::uint32_t>(i);
        const std::uint32_t selfIndex = static_cast<std::uint32_t>(masters.size());

        auto translate = [&](const Key& k) -> std::uint32_t {
            auto it = emits.find(k);
            if (it != emits.end() && it->second.owned) {
                const std::uint32_t idx = iequals(it->second.dummy, dummy) ? selfIndex : masterIndex[to_lower(it->second.dummy)];
                return (idx << 24) | it->second.newLocal;
            }
            return (masterIndex[to_lower(entries[k.owner].name)] << 24) | k.local;
        };

        // Records grouped by type.
        std::map<std::uint32_t, Out> groups;
        std::size_t recordCount = 0;
        std::uint32_t maxLocal = 0x7FF;
        for (const auto* e : recs) {
            const Version& v = e->second.version;
            std::vector<std::uint8_t> data = v.record->data;
            for (std::uint32_t o : v.slots) {
                const std::uint32_t id = rd32(&data[o]);
                Key k;
                if (id && ResolveKey(lo, *v.module, id, k))
                    wr32(&data[o], translate(k));
            }
            const std::uint32_t formID = translate(e->first);
            if (e->second.owned)
                maxLocal = std::max(maxLocal, e->second.newLocal);

            Out& g = groups[v.record->type];
            g.u32(v.record->type);
            g.u32(static_cast<std::uint32_t>(data.size()));
            g.u32(v.record->flags & ~0x00040000u);   // written uncompressed
            g.u32(formID);
            g.u32(v.record->vcInfo);
            g.u16(v.record->formVersion);
            g.u16(v.record->unknown);
            g.bytes(data.data(), data.size());
            ++recordCount;
        }

        // TES4 header
        Out hdr;
        {
            float version = 1.0f;
            std::uint32_t numRecords = static_cast<std::uint32_t>(recordCount + groups.size());
            std::uint32_t nextObject = maxLocal + 1;
            Out h;
            h.bytes(&version, 4);
            h.u32(numRecords);
            h.u32(nextObject);
            hdr.sub(S("HEDR"), h.b.data(), h.b.size());
            const char author[] = "aSWMultiplexer";
            hdr.sub(S("CNAM"), author, sizeof(author));
            for (const auto& m : masters) {
                hdr.sub(S("MAST"), m.c_str(), m.size() + 1);
                const std::uint64_t zero = 0;
                hdr.sub(S("DATA"), &zero, 8);
            }
            const std::uint32_t incc = 0;
            hdr.sub(S("INCC"), &incc, 4);
        }

        Out file;
        file.u32(S("TES4"));
        file.u32(static_cast<std::uint32_t>(hdr.b.size()));
        file.u32(0);
        file.u32(0);
        file.u32(0);
        file.u16(131);
        file.u16(0);
        file.bytes(hdr.b.data(), hdr.b.size());
        for (std::uint32_t t : kGroupOrder)
            if (groups.count(t))
                WriteGroup(file, t, groups[t].b);

        CompiledOutput out;
        out.dummy = dummy;
        out.file = CompiledDir() / dummy;
        out.records = recordCount;
        out.masters = masters;
        {
            std::ofstream f(out.file, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(file.b.data()), static_cast<std::streamsize>(file.b.size()));
            if (!f) {
                result.error = "could not write " + out.file.string();
                logf("Compiler: %s", result.error.c_str());
                continue;
            }
        }
        result.outputs.push_back(std::move(out));
    }

    formMap.Save(MultiplexerFile("FormMap.tsv"));

    // ------------------------------------------------------------------
    // 5. Plan, sources, archives
    // ------------------------------------------------------------------
    std::set<std::string> writtenDummies;
    for (const auto& o : result.outputs)
        writtenDummies.insert(to_lower(o.dummy));

    for (auto& c : cands) {
        if (c.routed && !writtenDummies.count(to_lower(c.dummy)))
            unroute(c, "its dummy plugin could not be written");

        CompilePlanEntry p;
        p.plugin = c.module->name;
        p.dummy = c.dummy;
        p.compiled = c.routed;
        p.reason = c.reason;
        p.archives = c.archives;
        for (const auto& r : c.module->records)
            (r.isOwned ? p.newRecords : p.overrides)++;
        result.plan.push_back(p);

        if (c.routed) {
            result.compiledPlugins.push_back(c.module->name);
            for (auto& o : result.outputs)
                if (iequals(o.dummy, c.dummy))
                    o.sources.push_back(c.module->name);
            for (const auto& a : c.archives)
                result.archives.push_back(a);
        }
    }

    // ------------------------------------------------------------------
    // 6. plugins.txt served to the game
    // ------------------------------------------------------------------
    {
        std::set<std::string> off;
        for (const auto& p : result.compiledPlugins)
            off.insert(to_lower(p));

        std::ostringstream txt;
        std::ifstream in(lo.PluginsTxtPath());
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            const std::string t = trim(line);
            if (t.empty() || t[0] == '#') {
                txt << line << "\r\n";
                continue;
            }
            const bool active = t[0] == '*';
            const std::string name = trim(active ? t.substr(1) : t);
            if (IsDummyPlugin(name)) {
                if (!writtenDummies.count(to_lower(name)))
                    txt << name << "\r\n";   // empty dummy: off, saves a slot
                continue;
            }
            if (active && off.count(to_lower(name)))
                txt << name << "\r\n";       // compiled: switched off
            else
                txt << line << "\r\n";
        }
        for (const auto& o : result.outputs)
            txt << "*" << o.dummy << "\r\n";

        result.pluginsTxt = CompiledDir() / "plugins.txt";
        std::ofstream outTxt(result.pluginsTxt, std::ios::binary | std::ios::trunc);
        outTxt << txt.str();
    }

    std::size_t compiled = result.compiledPlugins.size();
    logf("Compiler: %zu plugins compiled into %zu dummy plugins (%zu stay in the load order).",
        compiled, result.outputs.size(), result.plan.size() - compiled);
    for (const auto& p : result.plan)
        if (!p.compiled)
            logf("  stays: %s - %s", p.plugin.c_str(), p.reason.c_str());

    result.ok = result.error.empty();
    return result;
}

// ============================================================================
// Cache
// ============================================================================

std::string ComputeCompileFingerprint()
{
    std::string s = "format=" + std::to_string(kCompilerFormatVersion) + "\n";
    s += "autoRoute=" + std::to_string(g_autoRoute) + "\n";

    const LoadOrder& lo = GetLoadOrder();
    s += "pluginsTxt=" + FileStamp(lo.PluginsTxtPath()) + "\n";
    for (const auto& e : lo.Entries())
        s += e.name + "=" + FileStamp(find_plugin_path(e.name)) + "\n";
    for (const auto& d : DummySlots())
        s += std::string(d.name) + "=" + FileStamp(find_plugin_path(d.name)) + "\n";
    for (const auto& kv : ListDataFolder(fs::path("F4SE") / "Plugins"))
        if (iends_with(kv.first, ".dll"))
            s += kv.first + "=" + FileStamp(kv.second) + "\n";
    for (const char* f : { "protected_plugins.json", "multiplexer.ini", "loadorder_mapped_filtered_clean.csv" })
        s += std::string(f) + "=" + FileStamp(MultiplexerFile(f)) + "\n";
    s += "ba2=";
    for (const auto& kv : ListDataFolder(""))
        if (iends_with(kv.first, ".ba2"))
            s += kv.first + ";";
    s += "\nmcm=" + std::to_string(Fnv([] {
        std::string all;
        for (const auto& root : DataRoots()) {
            std::error_code ec;
            for (fs::directory_iterator it(root / "MCM" / "Config", ec), end; !ec && it != end; it.increment(ec))
                all += it->path().filename().string() + FileStamp(it->path() / "config.json");
        }
        return all;
    }()));
    return Hex(Fnv(s), 16);
}

bool LoadCachedCompile(const std::string& fingerprint, CompileResult& result)
{
    std::ifstream fp(CompiledDir() / "fingerprint.txt");
    std::string saved;
    if (!std::getline(fp, saved) || trim(saved) != fingerprint)
        return false;

    std::ifstream in(CompiledDir() / "manifest.tsv");
    if (!in)
        return false;

    CompileResult r;
    std::string line;
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::stringstream ss(line);
        std::string part;
        while (std::getline(ss, part, '\t'))
            f.push_back(part);
        if (f.empty())
            continue;
        if (f[0] == "output" && f.size() >= 3) {
            CompiledOutput o;
            o.dummy = f[1];
            o.records = static_cast<std::size_t>(std::stoul(f[2]));
            o.file = CompiledDir() / o.dummy;
            std::error_code ec;
            if (!fs::is_regular_file(o.file, ec))
                return false;
            for (std::size_t i = 3; i < f.size(); ++i)
                o.sources.push_back(f[i]);
            r.outputs.push_back(std::move(o));
        }
        else if (f[0] == "compiled" && f.size() >= 2) r.compiledPlugins.push_back(f[1]);
        else if (f[0] == "archive" && f.size() >= 2) r.archives.push_back(f[1]);
        else if (f[0] == "plan" && f.size() >= 5) {
            CompilePlanEntry p;
            p.plugin = f[1];
            p.dummy = f[2];
            p.compiled = f[3] == "1";
            p.reason = f[4];
            r.plan.push_back(std::move(p));
        }
    }
    r.pluginsTxt = CompiledDir() / "plugins.txt";
    std::error_code ec;
    if (!fs::is_regular_file(r.pluginsTxt, ec))
        return false;

    r.ok = true;
    r.fromCache = true;
    result = std::move(r);
    return true;
}

void SaveCompileFingerprint(const std::string& fingerprint, const CompileResult& result)
{
    {
        std::ofstream out(CompiledDir() / "manifest.tsv", std::ios::trunc);
        for (const auto& o : result.outputs) {
            out << "output\t" << o.dummy << '\t' << o.records;
            for (const auto& s : o.sources)
                out << '\t' << s;
            out << '\n';
        }
        for (const auto& p : result.compiledPlugins)
            out << "compiled\t" << p << '\n';
        for (const auto& a : result.archives)
            out << "archive\t" << a << '\n';
        for (const auto& p : result.plan)
            out << "plan\t" << p.plugin << '\t' << p.dummy << '\t' << (p.compiled ? 1 : 0) << '\t' << p.reason << '\n';
    }
    std::ofstream fp(CompiledDir() / "fingerprint.txt", std::ios::trunc);
    fp << fingerprint << '\n';
}
