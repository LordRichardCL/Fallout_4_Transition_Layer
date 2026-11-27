#include "pch.h"
#include "recorddefs.hpp"

#include "scanner.hpp"   // FourCCToString

#include <cstring>
#include <unordered_map>

namespace recdefs
{
    namespace
    {
        std::uint32_t S(const char* s)
        {
            return std::uint32_t(std::uint8_t(s[0])) | (std::uint32_t(std::uint8_t(s[1])) << 8) |
                   (std::uint32_t(std::uint8_t(s[2])) << 16) | (std::uint32_t(std::uint8_t(s[3])) << 24);
        }
        std::uint32_t rd32(const std::uint8_t* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
        std::uint16_t rd16(const std::uint8_t* p) { std::uint16_t v; std::memcpy(&v, p, 2); return v; }

        enum class FK { NoRefs, FormId, FormIdArray, Struct, StructArray, ObjectTemplate, OmodData, Condition, BookData, Reject };

        struct FieldRule
        {
            FK kind = FK::NoRefs;
            std::vector<std::uint16_t> offsets;
            std::uint16_t stride = 0;
            std::uint16_t requiredSize = 0;
            const char* why = nullptr;
        };

        using RuleMap = std::unordered_map<std::uint32_t, FieldRule>;

        FieldRule rule(FK k) { FieldRule r; r.kind = k; return r; }
        FieldRule noRefs() { return rule(FK::NoRefs); }
        FieldRule formId() { FieldRule r = rule(FK::FormId); r.requiredSize = 4; return r; }
        FieldRule formIdArray() { return rule(FK::FormIdArray); }
        FieldRule structAt(std::vector<std::uint16_t> o, std::uint16_t req = 0) { FieldRule r = rule(FK::Struct); r.offsets = std::move(o); r.requiredSize = req; return r; }
        FieldRule structArray(std::uint16_t stride, std::vector<std::uint16_t> o) { FieldRule r = rule(FK::StructArray); r.stride = stride; r.offsets = std::move(o); return r; }
        FieldRule reject(const char* why) { FieldRule r = rule(FK::Reject); r.why = why; return r; }

        // --------------------------------------------------------------
        // Subrecords shared by most record types (Renewed buildCommon,
        // plus the model / effect / condition regions).
        // --------------------------------------------------------------
        const RuleMap& Common()
        {
            static const RuleMap c = [] {
                RuleMap m;
                for (const char* s : { "EDID", "FULL", "DESC", "OBND", "XALG", "KSIZ", "MODL", "MOD2", "MOD3", "MOD4", "MOD5",
                                       "DMDL", "ICON", "MICO", "ICO2", "MIC2", "MODT", "MO2T", "MO3T", "MO4T", "MO5T", "DMDT",
                                       "MODC", "MO2C", "MO3C", "MO4C", "MO5C", "DMDC", "MODF", "MO2F", "MO3F", "MO4F", "MO5F",
                                       "EFIT", "EAMT", "CITC", "DEST", "DSTA", "DSTF", "OBTE", "OBTF", "STOP", "FLTR", "ATTX",
                                       "CIS1", "CIS2" })
                    m[S(s)] = noRefs();
                for (const char* s : { "PTRN", "MODS", "MO2S", "MO3S", "MO4S", "MO5S", "DMDS", "YNAM", "ZNAM", "ETYP", "BIDS",
                                       "BAMT", "EITM", "INRD", "FIMD", "EFID", "CUSD", "STCP" })
                    m[S(s)] = formId();
                m[S("KWDA")] = formIdArray();
                m[S("APPR")] = formIdArray();
                m[S("DSTD")] = structAt({ 8, 12 }, 20);
                m[S("DAMC")] = structArray(8, { 0 });
                m[S("DAMA")] = structArray(8, { 0 });
                m[S("PRPS")] = structArray(8, { 0 });
                m[S("OBTS")] = rule(FK::ObjectTemplate);
                m[S("CTDA")] = rule(FK::Condition);
                m[S("VMAD")] = reject("has scripts (VMAD)");
                return m;
            }();
            return c;
        }

        // --------------------------------------------------------------
        // Per-type subrecords (Renewed buildOldGen). A per-type entry
        // overrides the common one (e.g. ARMO MODL is a FormID).
        // --------------------------------------------------------------
        const std::unordered_map<std::uint32_t, RuleMap>& Types()
        {
            static const std::unordered_map<std::uint32_t, RuleMap> t = [] {
                std::unordered_map<std::uint32_t, RuleMap> m;
                auto lvl = [](bool items) {
                    RuleMap r;
                    for (const char* s : { "LVLD", "LVLM", "LVLF", "LLCT" })
                        r[S(s)] = noRefs();
                    r[S("LVLG")] = formId();
                    r[S("LVLO")] = structAt({ 4 }, 12);
                    r[S("LLKC")] = structArray(8, { 0 });
                    // COED: owner, then a global variable OR a rank depending on the owner's type.
                    r[S("COED")] = reject("has owner data (COED)");
                    if (items) {
                        r[S("LVSG")] = formId();
                        r[S("ONAM")] = noRefs();
                    }
                    return r;
                };

                m[S("WEAP")] = { { S("DNAM"), structAt({ 0, 40, 44, 73, 77, 81, 85, 89, 93, 97, 101 }) },
                                 { S("MASE"), noRefs() }, { S("CRDT"), structAt({ 8 }) }, { S("FNAM"), structAt({ 29 }) },
                                 { S("INAM"), formId() }, { S("WAMD"), formId() }, { S("WZMD"), formId() },
                                 { S("CNAM"), formId() }, { S("LNAM"), formId() }, { S("NNAM"), noRefs() } };
                m[S("ARMO")] = { { S("MODL"), formId() }, { S("INDX"), noRefs() }, { S("BOD2"), noRefs() },
                                 { S("RNAM"), formId() }, { S("DATA"), noRefs() }, { S("FNAM"), noRefs() },
                                 { S("TNAM"), formId() }, { S("BMCT"), noRefs() } };
                m[S("AMMO")] = { { S("DATA"), noRefs() }, { S("DNAM"), structAt({ 0 }, 16) }, { S("ONAM"), noRefs() },
                                 { S("NAM1"), noRefs() }, { S("NAM2"), noRefs() } };
                m[S("OMOD")] = { { S("DATA"), rule(FK::OmodData) }, { S("MNAM"), formIdArray() }, { S("FNAM"), formIdArray() },
                                 { S("LNAM"), formId() }, { S("NAM1"), noRefs() } };
                m[S("COBJ")] = { { S("FVPA"), structArray(8, { 0 }) }, { S("CNAM"), formId() }, { S("BNAM"), formId() },
                                 { S("FNAM"), formIdArray() }, { S("INTV"), noRefs() }, { S("ANAM"), formId() } };
                m[S("KYWD")] = { { S("CNAM"), noRefs() }, { S("DNAM"), noRefs() }, { S("TNAM"), noRefs() },
                                 { S("DATA"), formId() }, { S("NNAM"), noRefs() } };
                m[S("LVLI")] = lvl(true);
                m[S("LVLN")] = lvl(false);
                m[S("LVSP")] = { { S("LVLD"), noRefs() }, { S("LVLM"), noRefs() }, { S("LVLF"), noRefs() },
                                 { S("LLCT"), noRefs() }, { S("LVLO"), structAt({ 4 }, 12) } };
                m[S("FLST")] = { { S("LNAM"), formId() } };
                m[S("INGR")] = { { S("DATA"), noRefs() }, { S("ENIT"), noRefs() } };
                m[S("ALCH")] = { { S("DATA"), noRefs() }, { S("ENIT"), structAt({ 8, 16 }, 20) }, { S("DNAM"), noRefs() } };
                m[S("MISC")] = { { S("DATA"), noRefs() }, { S("CVPA"), structArray(8, { 0 }) }, { S("CDIX"), noRefs() } };
                m[S("BOOK")] = { { S("DATA"), noRefs() }, { S("DNAM"), rule(FK::BookData) }, { S("INAM"), formId() },
                                 { S("CNAM"), noRefs() } };
                m[S("NOTE")] = { { S("DNAM"), noRefs() }, { S("DATA"), noRefs() }, { S("SNAM"), formId() },
                                 { S("PNAM"), noRefs() }, { S("TNAM"), noRefs() } };
                m[S("KEYM")] = { { S("DATA"), noRefs() } };
                m[S("SPEL")] = { { S("SPIT"), structAt({ 32 }, 36) } };
                m[S("MESG")] = { { S("QNAM"), formId() }, { S("DNAM"), noRefs() }, { S("TNAM"), noRefs() },
                                 { S("SNAM"), noRefs() }, { S("NNAM"), noRefs() }, { S("ITXT"), noRefs() }, { S("INAM"), formId() } };
                m[S("ARMA")] = { { S("BOD2"), noRefs() }, { S("BSMB"), noRefs() }, { S("BSMP"), noRefs() },
                                 { S("BSMS"), noRefs() }, { S("RNAM"), formId() }, { S("DNAM"), noRefs() },
                                 { S("MODL"), formId() }, { S("NAM0"), formId() }, { S("NAM1"), formId() },
                                 { S("NAM2"), formId() }, { S("NAM3"), formId() }, { S("SNDD"), formId() }, { S("ONAM"), formId() } };
                m[S("OTFT")] = { { S("INAM"), formIdArray() } };
                m[S("CONT")] = { { S("COCT"), noRefs() }, { S("CNTO"), structAt({ 0 }, 8) },
                                 { S("COED"), reject("has owner data (COED)") }, { S("DATA"), noRefs() },
                                 { S("SNAM"), formId() }, { S("QNAM"), formId() }, { S("FTYP"), formId() },
                                 { S("NTRM"), formId() }, { S("ONAM"), formId() }, { S("TNAM"), formId() } };
                m[S("CMPO")] = { { S("CUSD"), formId() }, { S("DATA"), noRefs() }, { S("MNAM"), formId() }, { S("GNAM"), formId() } };
                m[S("GLOB")] = { { S("FNAM"), noRefs() }, { S("FLTV"), noRefs() } };
                m[S("TXST")] = { { S("TX00"), noRefs() }, { S("TX01"), noRefs() }, { S("TX02"), noRefs() }, { S("TX03"), noRefs() },
                                 { S("TX04"), noRefs() }, { S("TX05"), noRefs() }, { S("TX06"), noRefs() }, { S("TX07"), noRefs() },
                                 { S("DODT"), noRefs() }, { S("DNAM"), noRefs() }, { S("MNAM"), noRefs() } };
                m[S("MSWP")] = { { S("FNAM"), noRefs() }, { S("BNAM"), noRefs() }, { S("SNAM"), noRefs() }, { S("CNAM"), noRefs() } };
                m[S("INNR")] = { { S("UNAM"), noRefs() }, { S("VNAM"), noRefs() }, { S("WNAM"), noRefs() },
                                 { S("XNAM"), noRefs() }, { S("YNAM"), noRefs() } };
                m[S("ENCH")] = { { S("ENIT"), structAt({ 28, 32 }, 36) } };
                m[S("MGEF")] = { { S("DATA"), structAt({ 8, 12, 16, 24, 32, 36, 68, 72, 76, 88, 92, 96, 100, 108, 116, 120, 124,
                                                         128, 132, 136 }, 152) },
                                 { S("ESCE"), formIdArray() }, { S("SNDD"), structArray(8, { 4 }) }, { S("DNAM"), noRefs() },
                                 { S("MDOB"), formId() } };
                m[S("IPDS")] = { { S("PNAM"), structAt({ 0, 4 }, 8) } };
                m[S("AORU")] = { { S("AOR2"), noRefs() } };
                m[S("STAT")] = { { S("NVNM"), noRefs() }, { S("FTYP"), formId() }, { S("DNAM"), structAt({ 4 }) }, { S("MNAM"), noRefs() } };
                m[S("SCOL")] = { { S("ONAM"), formId() }, { S("DATA"), noRefs() } };
                m[S("MSTT")] = { { S("NVNM"), noRefs() }, { S("DATA"), noRefs() }, { S("SNAM"), formId() } };
                m[S("ACTI")] = { { S("NVNM"), noRefs() }, { S("FTYP"), formId() }, { S("NTRM"), formId() }, { S("PNAM"), noRefs() },
                                 { S("SNAM"), formId() }, { S("VNAM"), formId() }, { S("WNAM"), formId() }, { S("FNAM"), noRefs() },
                                 { S("KNAM"), formId() }, { S("RADR"), structAt({ 0 }) } };
                m[S("LIGH")] = { { S("DATA"), noRefs() }, { S("FNAM"), noRefs() }, { S("NAM0"), noRefs() },
                                 { S("LNAM"), formId() }, { S("WGDR"), formId() }, { S("SNAM"), formId() } };
                m[S("FLOR")] = { { S("PNAM"), noRefs() }, { S("FNAM"), noRefs() }, { S("PFIG"), formId() },
                                 { S("SNAM"), formId() }, { S("PFPC"), noRefs() } };
                m[S("TREE")] = { { S("PFIG"), formId() }, { S("SNAM"), formId() }, { S("PFPC"), noRefs() }, { S("CNAM"), noRefs() } };
                m[S("PROJ")] = { { S("DNAM"), structAt({ 16, 20, 32, 36, 52, 56, 60, 80, 84, 89 }) }, { S("NAM1"), noRefs() },
                                 { S("NAM2"), noRefs() }, { S("VNAM"), noRefs() } };
                m[S("EXPL")] = { { S("DATA"), structAt({ 0, 4, 8, 12, 16, 20 }) }, { S("MNAM"), formId() } };
                m[S("IPCT")] = { { S("DATA"), noRefs() }, { S("DODT"), noRefs() }, { S("DNAM"), formId() }, { S("ENAM"), formId() },
                                 { S("SNAM"), formId() }, { S("NAM1"), formId() }, { S("NAM2"), formId() } };
                m[S("SOUN")] = { { S("SDSC"), formId() }, { S("REPT"), noRefs() } };
                m[S("AVIF")] = { { S("ANAM"), noRefs() }, { S("NAM0"), noRefs() }, { S("AVFL"), noRefs() }, { S("NAM1"), noRefs() } };
                m[S("EQUP")] = { { S("PNAM"), formIdArray() }, { S("DATA"), noRefs() } };
                m[S("LSCR")] = { { S("DESC"), noRefs() }, { S("NNAM"), formId() }, { S("TNAM"), formId() },
                                 { S("ZNAM"), noRefs() }, { S("ONAM"), noRefs() } };
                m[S("DMGT")] = { { S("DNAM"), structArray(8, { 0, 4 }) } };
                m[S("ZOOM")] = { { S("GNAM"), structAt({ 8 }, 24) } };
                m[S("AMDL")] = { { S("DNAM"), noRefs() } };
                m[S("ARTO")] = { { S("DNAM"), noRefs() } };
                m[S("MATO")] = {};
                m[S("KSSM")] = { { S("DNAM"), formId() }, { S("ENAM"), formId() }, { S("VNAM"), formId() }, { S("TNAM"), noRefs() },
                                 { S("RNAM"), structAt({ 4 }, 8) }, { S("KNAM"), formId() } };
                m[S("LCRT")] = { { S("CNAM"), noRefs() } };
                m[S("TRNS")] = { { S("DATA"), noRefs() } };
                m[S("EYES")] = { { S("DATA"), noRefs() } };
                m[S("DUAL")] = { { S("DATA"), structAt({ 0, 4, 8, 12, 16 }, 24) } };
                return m;
            }();
            return t;
        }

        // Fallout 4 condition functions: parameter kinds (0 none, 1 FormID,
        // 2 FormID unless the condition uses aliases / package data).
        struct CondFn { std::uint16_t index; std::uint8_t p1, p2; };
        const CondFn kConditionFunctions[] = {
#include "condition_functions.inc"
        };

        const std::unordered_map<std::uint16_t, std::uint8_t>& ConditionTable()
        {
            static const std::unordered_map<std::uint16_t, std::uint8_t> t = [] {
                std::unordered_map<std::uint16_t, std::uint8_t> m;
                for (const auto& f : kConditionFunctions)
                    m[f.index] = static_cast<std::uint8_t>(f.p1 | (f.p2 << 4));
                return m;
            }();
            return t;
        }

        // CTDA (32 bytes): flags, comparison value (a global when flags & 4),
        // function, two parameters, run-on type, reference (run on 2).
        bool DecodeCondition(const std::uint8_t* d, std::size_t size, std::size_t base, std::vector<std::uint32_t>& slots)
        {
            if (size != 32)
                return false;
            const std::uint8_t flags = d[0];
            if (flags & 0x04)
                slots.push_back(static_cast<std::uint32_t>(base + 4));
            const std::uint16_t fn = rd16(d + 8);
            const std::uint32_t runOn = rd32(d + 20);
            auto it = ConditionTable().find(fn);
            if (it == ConditionTable().end())
                return false;   // unknown function: parameters not described
            for (int k = 1; k <= 2; ++k) {
                std::uint8_t kind = k == 1 ? (it->second & 0x0F) : (it->second >> 4);
                if (kind == 2) {
                    const bool alias = (flags & 0x02) && !(k == 1 && fn == 161 && runOn == 5);
                    kind = (alias || (flags & 0x08)) ? 0 : 1;
                }
                if (kind == 1)
                    slots.push_back(static_cast<std::uint32_t>(base + (k == 1 ? 12 : 16)));
            }
            if (runOn == 2)
                slots.push_back(static_cast<std::uint32_t>(base + 24));
            return true;
        }

        // Object modification properties (24 bytes; a FormID at +12 for value types 4 and 6).
        bool Properties(const std::uint8_t* d, std::size_t size, std::size_t& o, std::uint32_t count, std::size_t base,
                        std::vector<std::uint32_t>& slots)
        {
            for (std::uint32_t p = 0; p < count; ++p, o += 24) {
                if (o + 24 > size)
                    return false;
                if (d[o] == 4 || d[o] == 6)
                    slots.push_back(static_cast<std::uint32_t>(base + o + 12));
            }
            return true;
        }

        bool DecodeObjectTemplate(const std::uint8_t* d, std::size_t size, std::size_t base, std::vector<std::uint32_t>& slots)
        {
            if (size < 16)
                return false;
            const std::uint32_t includes = rd32(d), properties = rd32(d + 4);
            const std::uint8_t keywords = d[15];
            if (16ull + keywords * 4ull + 2 + includes * 7ull + properties * 24ull != size)
                return false;
            std::size_t o = 16;
            for (std::uint8_t k = 0; k < keywords; ++k, o += 4)
                slots.push_back(static_cast<std::uint32_t>(base + o));
            o += 2;
            for (std::uint32_t k = 0; k < includes; ++k, o += 7)
                slots.push_back(static_cast<std::uint32_t>(base + o));
            return Properties(d, size, o, properties, base, slots);
        }

        // OMOD DATA: includes, properties, form type, attach point keyword,
        // attach parent slots, items, includes (7 bytes), properties.
        bool DecodeOmodData(const std::uint8_t* d, std::size_t size, std::size_t base, std::vector<std::uint32_t>& slots)
        {
            if (size < 18)
                return false;
            const std::uint32_t includes = rd32(d), properties = rd32(d + 4);
            std::size_t o = 8 + 2 + 4 + 2;       // two bools, form type, max rank + level tier
            if (o + 8 > size)
                return false;
            slots.push_back(static_cast<std::uint32_t>(base + o));   // attach point keyword
            o += 4;
            const std::uint32_t parents = rd32(d + o);
            o += 4;
            if (parents > size / 4 || o + parents * 4ull + 4 > size)
                return false;
            for (std::uint32_t k = 0; k < parents; ++k, o += 4)
                slots.push_back(static_cast<std::uint32_t>(base + o));
            const std::uint32_t items = rd32(d + o);
            o += 4;
            if (items > size / 8 || o + items * 8ull > size)
                return false;
            o += items * 8ull;
            if (o + includes * 7ull > size)
                return false;
            for (std::uint32_t k = 0; k < includes; ++k, o += 7)
                slots.push_back(static_cast<std::uint32_t>(base + o));
            if (!Properties(d, size, o, properties, base, slots))
                return false;
            return o == size;
        }

        // BOOK DNAM: flags, then an actor value (0x01), spell (0x04) or perk
        // (0x10) at +1, then the text offset to +13.
        bool DecodeBookData(const std::uint8_t* d, std::size_t size, std::size_t base, std::vector<std::uint32_t>& slots)
        {
            if (size == 0)
                return true;
            if (size > 13)
                return false;
            if (size >= 5 && (d[0] & 0x15))
                slots.push_back(static_cast<std::uint32_t>(base + 1));
            return true;
        }
    }

    // ------------------------------------------------------------------
    // Public
    // ------------------------------------------------------------------

    bool IsSupportedType(std::uint32_t sig)
    {
        return Types().count(sig) != 0;
    }

    const std::vector<std::uint32_t>& SupportedTypes()
    {
        static const std::vector<std::uint32_t> v = [] {
            std::vector<std::uint32_t> out;
            for (const auto& kv : Types())
                out.push_back(kv.first);
            return out;
        }();
        return v;
    }

    int GroupRank(std::uint32_t sig)
    {
        // Fallout4.esm's top-level group order (Renewed record catalogue).
        static const char* const order[] = {
            "GMST", "KYWD", "LCRT", "AACT", "TRNS", "CMPO", "TXST", "GLOB", "DMGT", "CLAS", "FACT", "HDPT", "EYES", "RACE",
            "SOUN", "ASPC", "MGEF", "LTEX", "ENCH", "SPEL", "ACTI", "TACT", "ARMO", "BOOK", "CONT", "DOOR", "INGR", "LIGH",
            "MISC", "STAT", "SCOL", "MSTT", "GRAS", "TREE", "FLOR", "FURN", "WEAP", "AMMO", "NPC_", "PLYR", "LVLN", "KEYM",
            "ALCH", "IDLM", "NOTE", "PROJ", "HAZD", "BNDS", "TERM", "LVLI", "WTHR", "CLMT", "SPGD", "RFCT", "REGN", "NAVI",
            "CELL", "WRLD", "QUST", "IDLE", "PACK", "CSTY", "LSCR", "LVSP", "ANIO", "WATR", "EFSH", "EXPL", "DEBR", "IMGS",
            "IMAD", "FLST", "PERK", "BPTD", "ADDN", "AVIF", "CAMS", "CPTH", "VTYP", "MATT", "IPCT", "IPDS", "ARMA", "ECZN",
            "LCTN", "MESG", "DOBJ", "DFOB", "LGTM", "MUSC", "FSTP", "FSTS", "SMBN", "SMQN", "SMEN", "DLBR", "MUST", "DLVW",
            "EQUP", "RELA", "SCEN", "ASTP", "OTFT", "ARTO", "MATO", "MOVT", "SNDR", "DUAL", "SNCT", "SOPM", "COLL", "CLFM",
            "REVB", "PKIN", "RFGP", "AMDL", "LAYR", "COBJ", "OMOD", "MSWP", "ZOOM", "INNR", "KSSM", "AECH", "SCCO", "AORU",
            "SCSN", "STAG", "NOCM", "LENS", "GDRY", "OVIS",
        };
        static const std::unordered_map<std::uint32_t, int> rank = [] {
            std::unordered_map<std::uint32_t, int> m;
            int i = 0;
            for (const char* s : order)
                m[S(s)] = i++;
            return m;
        }();
        auto it = rank.find(sig);
        return it == rank.end() ? 1000 : it->second;
    }

    const char* CategoryOf(std::uint32_t sig)
    {
        static const std::unordered_map<std::uint32_t, const char*> c = [] {
            std::unordered_map<std::uint32_t, const char*> m;
            for (const char* s : { "WEAP", "AMMO", "OMOD", "PROJ", "EXPL", "IPCT", "IPDS", "AMDL", "ZOOM", "DMGT", "INNR" })
                m[S(s)] = "Weapons";
            for (const char* s : { "ARMO", "ARMA", "OTFT", "EQUP" })
                m[S(s)] = "Armor";
            m[S("KYWD")] = "Keywords";
            for (const char* s : { "LVLI", "LVLN", "LVSP" })
                m[S(s)] = "LeveledLists";
            for (const char* s : { "COBJ", "CMPO", "MISC", "FLST" })
                m[S(s)] = "Crafting";
            for (const char* s : { "ALCH", "INGR", "BOOK", "NOTE", "KEYM" })
                m[S(s)] = "Consumables";
            for (const char* s : { "MGEF", "ENCH", "SPEL", "DUAL" })
                m[S(s)] = "Effects";
            for (const char* s : { "STAT", "SCOL", "MSTT", "ACTI", "LIGH", "FLOR", "TREE", "CONT", "TXST", "MSWP", "MATO", "ARTO" })
                m[S(s)] = "World";
            return m;
        }();
        auto it = c.find(sig);
        return it == c.end() ? "Other" : it->second;
    }

    std::string CollectFormIDSlots(std::uint32_t type, const std::vector<std::uint8_t>& data, std::vector<std::uint32_t>& slots)
    {
        auto typeIt = Types().find(type);
        if (typeIt == Types().end())
            return FourCCToString(type) + " records cannot be compiled";
        const RuleMap& typeRules = typeIt->second;
        const RuleMap& common = Common();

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

            if (sig == S("XXXX")) {
                if (size >= 4)
                    pendingLarge = rd32(d);
                continue;
            }

            const FieldRule* r = nullptr;
            if (auto it = typeRules.find(sig); it != typeRules.end())
                r = &it->second;
            else if (auto jt = common.find(sig); jt != common.end())
                r = &jt->second;
            if (!r)
                return "unknown subrecord " + FourCCToString(sig) + " in " + FourCCToString(type);

            switch (r->kind) {
            case FK::NoRefs:
                break;
            case FK::Reject:
                return r->why;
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
                if (r->requiredSize && size != r->requiredSize)
                    return "unexpected size of " + FourCCToString(sig);
                for (std::uint16_t o : r->offsets)
                    if (o + 4u <= size)
                        slots.push_back(static_cast<std::uint32_t>(base + o));
                break;
            case FK::StructArray:
                if (!r->stride || size % r->stride)
                    return "unexpected size of " + FourCCToString(sig);
                for (std::size_t e = 0; e < size; e += r->stride)
                    for (std::uint16_t o : r->offsets)
                        slots.push_back(static_cast<std::uint32_t>(base + e + o));
                break;
            case FK::ObjectTemplate:
                if (!DecodeObjectTemplate(d, size, base, slots))
                    return "object template (OBTS) not decodable";
                break;
            case FK::OmodData:
                if (!DecodeOmodData(d, size, base, slots))
                    return "object modification data not decodable";
                break;
            case FK::Condition:
                if (!DecodeCondition(d, size, base, slots))
                    return "condition with an unknown function";
                break;
            case FK::BookData:
                if (!DecodeBookData(d, size, base, slots))
                    return "book data not decodable";
                break;
            }
        }
        if (offset != data.size())
            return "trailing bytes after subrecords";
        return {};
    }
}
