#include "pch.h"
#include "autoroute.hpp"
#include "compiler.hpp"
#include "config.hpp"
#include "identity.h"
#include "loadorder.hpp"
#include "scanner.hpp"
#include "utils.hpp"
#include <zlib.h>
#include <iostream>
#include <sstream>
#include <map>
namespace fs = std::filesystem;
unsigned GetPrivateProfileIntA(const char*, const char* key, int def, const char*) { return std::string(key) == "bEnableDebugLogging" ? 1 : def; }
DWORD GetPrivateProfileStringA(const char*, const char*, const char* def, char* out, DWORD n, const char*) { std::snprintf(out, n, "%s", def); return (DWORD)std::strlen(out); }
bool g_consoleActive = false;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } } while (0)

struct Buf { std::vector<uint8_t> b;
  void u8(uint8_t v){ b.push_back(v);} void u16(uint16_t v){ b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v+2);}
  void u32(uint32_t v){ b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v+4);} void sig(const char* s){ b.insert(b.end(), s, s+4);}
  void bytes(const std::vector<uint8_t>& o){ b.insert(b.end(), o.begin(), o.end()); } };
static std::vector<uint8_t> sub(const char* s, const std::vector<uint8_t>& d){ Buf x; x.sig(s); x.u16((uint16_t)d.size()); x.bytes(d); return x.b; }
static std::vector<uint8_t> zstr(const std::string& s){ std::vector<uint8_t> v(s.begin(), s.end()); v.push_back(0); return v; }
static std::vector<uint8_t> u32v(std::initializer_list<uint32_t> l){ Buf x; for (auto v: l) x.u32(v); return x.b; }
static std::vector<uint8_t> rec(const char* type, uint32_t flags, uint32_t formID, std::vector<uint8_t> data, bool compress=false){
  if (compress) { uLongf n = compressBound(data.size()); std::vector<uint8_t> c(n); compress2(c.data(), &n, data.data(), data.size(), 6); c.resize(n);
    Buf p; p.u32((uint32_t)data.size()); p.bytes(c); data = p.b; flags |= 0x40000; }
  Buf x; x.sig(type); x.u32((uint32_t)data.size()); x.u32(flags); x.u32(formID); x.u32(0x1234); x.u16(131); x.u16(1); x.bytes(data); return x.b; }
static std::vector<uint8_t> grup(const char* label, const std::vector<uint8_t>& content){
  Buf x; x.sig("GRUP"); x.u32((uint32_t)content.size()+24); x.sig(label); x.u32(0); x.u32(0); x.u32(0); x.bytes(content); return x.b; }
static std::vector<uint8_t> tes4(uint32_t flags, const std::vector<std::string>& masters){
  Buf d; Buf h; h.u32(0x3F800000); h.u32(0); h.u32(0x800); d.bytes(sub("HEDR", h.b));
  for (auto& m: masters){ d.bytes(sub("MAST", zstr(m))); d.bytes(sub("DATA", std::vector<uint8_t>(8,0))); }
  return rec("TES4", flags, 0, d.b); }
static std::vector<uint8_t> cat(std::vector<std::vector<uint8_t>> parts){ std::vector<uint8_t> r; for (auto& x: parts) r.insert(r.end(), x.begin(), x.end()); return r; }
static void write(const fs::path& p, std::vector<std::vector<uint8_t>> parts){ std::ofstream o(p, std::ios::binary); for (auto& x: parts) o.write((const char*)x.data(), x.size()); }
static std::vector<uint8_t> lvlo(uint32_t id){ Buf x; x.u16(1); x.u16(0); x.u32(id); x.u16(1); x.u8(0); x.u8(0); return x.b; }
static std::vector<uint8_t> weapDnam(uint32_t ammo){ std::vector<uint8_t> d(132, 0); std::memcpy(d.data(), &ammo, 4); float f = 1.5f; std::memcpy(&d[4], &f, 4); return d; }
static std::vector<uint8_t> obts(uint32_t kw, uint32_t omod){ Buf x; x.u32(1); x.u32(1); for (int i=0;i<7;i++) x.u8(0); x.u8(1); x.u32(kw); x.u16(0);
  x.u32(omod); x.u8(1); x.u8(0); x.u8(0); /*property*/ x.u8(4); for(int i=1;i<12;i++) x.u8(0); x.u32(0x00000300); x.u32(0); x.u32(0); return x.b; }
static std::vector<uint8_t> ctda(uint16_t fn, uint32_t p1) { Buf x; x.u8(0); x.u8(0); x.u8(0); x.u8(0); x.u32(0x3F800000); x.u16(fn); x.u16(0); x.u32(p1); x.u32(0); x.u32(0); x.u32(0); x.u32(0); return x.b; }
static std::vector<uint8_t> omodData(uint32_t attachKw, uint32_t parent, uint32_t propForm) { Buf x; x.u32(0); x.u32(1); x.u8(0); x.u8(0); x.u32(0x57454150); x.u8(0); x.u8(0);
  x.u32(attachKw); x.u32(1); x.u32(parent); x.u32(0); /*property*/ x.u8(4); for (int i=1;i<12;i++) x.u8(0); x.u32(propForm); x.u32(0); x.u32(0); return x.b; }
static uint32_t rd32(const uint8_t* p){ uint32_t v; std::memcpy(&v, p, 4); return v; }

int main(int, char** argv) {
  fs::path root = argv[1], data = root / "Data";
  fs::create_directories(data / "F4SE" / "Plugins" / "Multiplexer");
  fs::create_directories(root / "AppData" / "Fallout4");
  const std::vector<std::string> fo4{"Fallout4.esm"};

  write(data / "Fallout4.esm", { tes4(1, {}), grup("KYWD", rec("KYWD", 0, 0x200, sub("EDID", zstr("vanillaKw")))),
        grup("LVLI", cat({ rec("LVLI", 0, 0x100, sub("EDID", zstr("LL_Vanilla"))), rec("LVLI", 0, 0x500, sub("EDID", zstr("LL_Fold"))),
                            rec("LVLI", 0, 0x600, sub("EDID", zstr("LL_Late"))) })) });
  for (const char* d : {"Dummy_Keywords_01.esp", "Dummy_Armor_01.esp", "Dummy_Weapons_01.esp", "Dummy_LeveledLists_01.esp"})
    write(data / d, { tes4(0, fo4) });
  write(data / "EarlyOverride.esp", { tes4(0, fo4), grup("QUST", rec("QUST", 0, 0x01000800, {})),
        grup("LVLI", rec("LVLI", 0, 0x100, sub("EDID", zstr("LL_Vanilla")))) });
  write(data / "WeapMod.esp", { tes4(0, fo4),
        grup("KYWD", rec("KYWD", 0, 0x01000800, sub("EDID", zstr("kwNew")))),
        grup("WEAP", rec("WEAP", 0, 0x01000801, cat({ sub("EDID", zstr("WeapNew")), sub("KSIZ", u32v({2})), sub("KWDA", u32v({0x01000800, 0x00000200})),
                       sub("DNAM", weapDnam(0x00000300)), sub("OBTE", u32v({1})), sub("OBTS", obts(0x01000800, 0x00000700)), sub("STOP", {}) }), true)),
        grup("LVLI", rec("LVLI", 0, 0x100, cat({ sub("EDID", zstr("LL_Vanilla")), sub("LVLO", lvlo(0x01000801)) }))),
        grup("COBJ", rec("COBJ", 0, 0x01000810, cat({ sub("EDID", zstr("CraftWeap")), sub("FVPA", u32v({0x00000300, 2})), sub("CTDA", ctda(560, 0x01000800)),
                       sub("CNAM", u32v({0x01000801})), sub("BNAM", u32v({0x00000200})) }))),
        grup("OMOD", rec("OMOD", 0, 0x01000811, cat({ sub("EDID", zstr("ModNew")), sub("DATA", omodData(0x01000800, 0x00000200, 0x01000801)) }))) });
  write(data / "WeapMod - Main.ba2", { {1,2,3} });
  write(data / "ArmorMod.esp", { tes4(0x200, fo4),
        grup("ARMO", rec("ARMO", 0, 0x01000801, cat({ sub("EDID", zstr("ArmorNew")), sub("INDX", {0,0}), sub("MODL", u32v({0x00000400})), sub("KSIZ", u32v({1})), sub("KWDA", u32v({0x00000200})) }))) });
  write(data / "PinnedMod.esp", { tes4(0, fo4), grup("WEAP", rec("WEAP", 0, 0x01000800, sub("EDID", zstr("PinnedWeap")))) });
  write(data / "Patch.esp", { tes4(0, {"Fallout4.esm", "PinnedMod.esp"}), grup("QUST", rec("QUST", 0, 0x02000800, {})) });
  write(data / "Scripted.esp", { tes4(0, fo4), grup("WEAP", rec("WEAP", 0, 0x01000800, cat({ sub("EDID", zstr("S")), sub("VMAD", {5,0,2,0,0,0}) }))) });
  write(data / "Quest.esp", { tes4(0, fo4), grup("WEAP", rec("WEAP", 0, 0x01000800, {})), grup("QUST", rec("QUST", 0, 0x01000801, {})) });
  write(data / "LvlMod.esp", { tes4(0, fo4), grup("LVLI", rec("LVLI", 0, 0x600, sub("LVLO", lvlo(0x00000200)))) });
  write(data / "LateQuest.esp", { tes4(0, fo4), grup("QUST", rec("QUST", 0, 0x01000800, {})), grup("LVLI", rec("LVLI", 0, 0x600, {})) });
  write(data / "LvlFold1.esp", { tes4(0, fo4), grup("LVLI", rec("LVLI", 0, 0x500, sub("EDID", zstr("Fold1")))) });
  write(data / "LvlFold2.esp", { tes4(0, fo4), grup("LVLI", rec("LVLI", 0, 0x500, sub("EDID", zstr("Fold2")))) });
  { std::ofstream o(root / "AppData" / "Fallout4" / "plugins.txt");
    o << "# This file is used by Fallout4 to keep track of your downloaded content.\n*EarlyOverride.esp\n*WeapMod.esp\n*Dummy_Weapons_01.esp\n*ArmorMod.esp\n*PinnedMod.esp\n*Patch.esp\n*Scripted.esp\n*Quest.esp\n*LvlMod.esp\n*LateQuest.esp\n*LvlFold1.esp\n*LvlFold2.esp\n"; }

  LoadConfig(); Identity_Initialize();
  CHECK(GetLoadOrder().Build());
  SlotDescriptor slot; std::vector<CSVSlot> routes;
  auto sum = BuildAutoRouting(slot, routes, true);
  CHECK(sum.activeDummies == 4);
  bool lightKept = false; for (auto& k : sum.kept) if (k.first == "ArmorMod.esp" && k.second.find("light") != std::string::npos) lightKept = true;
  CHECK(lightKept);   // ESL-flagged: not compiled by default
  g_compileLightPlugins = true;
  slot = SlotDescriptor(); routes.clear();
  sum = BuildAutoRouting(slot, routes, true);
  CHECK(routes.size() == 1 && routes[0].dummyPlugin == "Dummy_Keywords_01.esp");   // one pool, first dummy in load rank
  CompileOptions opt; opt.archiveBudget = 100;
  { CompileOptions few = opt; few.maxGeneralArchives = 0; few.dryRun = true;   // engine's archive limit reached: the plugin with an archive stays
    CompileResult rf = CompileRoutedPlugins(slot, routes, few);
    for (auto& p : rf.plan) if (p.plugin == "WeapMod.esp") CHECK(!p.compiled && p.reason.find("256 per type") != std::string::npos); }
  CompileResult r = CompileRoutedPlugins(slot, routes, opt);
  CHECK(r.ok);
  std::map<std::string, CompilePlanEntry> plan; for (auto& p : r.plan) plan[p.plugin] = p;
  auto compiled = [&](const char* n) { return plan.count(n) && plan[n].compiled; };
  CHECK(compiled("WeapMod.esp")); CHECK(compiled("ArmorMod.esp")); CHECK(compiled("LvlFold1.esp")); CHECK(compiled("LvlFold2.esp"));
  CHECK(!compiled("PinnedMod.esp") && plan["PinnedMod.esp"].reason.find("master of Patch.esp") != std::string::npos);
  CHECK(!compiled("Scripted.esp") && plan["Scripted.esp"].reason.find("VMAD") != std::string::npos);
  CHECK(!compiled("Quest.esp") && plan["Quest.esp"].reason.find("QUST") != std::string::npos);
  CHECK(!compiled("LvlMod.esp") && plan["LvlMod.esp"].reason.find("LateQuest.esp") != std::string::npos);
  for (auto& p : r.plan) std::cout << "  " << p.plugin << " -> " << p.dummy << " " << (p.compiled ? "COMPILED" : "stays: " + p.reason) << "\n";
  CHECK(r.archives.size() == 1 && r.archives[0] == "WeapMod - Main.ba2");
  CHECK(r.outputs.size() == 1);

  // Read the compiled plugins back with the scanner.
  SetDataRoots({ CompiledDir() }); ResetScannerCaches();
  ModuleDescriptor w; CHECK(scan_plugin_metadata("Dummy_Keywords_01.esp", w)); scan_plugin_records("Dummy_Keywords_01.esp", w);
  CHECK(w.masters.size() == 1 && w.masters[0] == "Fallout4.esm");
  const RawRecord *kw = nullptr, *wp = nullptr, *ll = nullptr, *co = nullptr, *om = nullptr, *ar = nullptr, *fo = nullptr;
  for (auto& rr : w.records) { if (rr.payload.editorName == "kwNew") kw = &rr; if (rr.payload.editorName == "WeapNew") wp = &rr; if (rr.payload.editorName == "LL_Vanilla") ll = &rr;
    if (rr.payload.editorName == "CraftWeap") co = &rr; if (rr.payload.editorName == "ModNew") om = &rr; if (rr.payload.editorName == "ArmorNew") ar = &rr; if (rr.payload.editorName == "Fold2") fo = &rr; }
  auto subAt = [](const RawRecord* rr, uint32_t sig) -> const uint8_t* { size_t o = 0; const auto& d = rr->data;
    while (o + 6 <= d.size()) { uint32_t s = rd32(&d[o]); uint16_t n; std::memcpy(&n, &d[o+4], 2); o += 6; if (s == sig) return &d[o]; o += n; } return nullptr; };
  CHECK(co && rd32(subAt(co, 0x41445443 /*CTDA*/) + 12) == 0x01000800);   // condition parameter rewritten
  CHECK(co && rd32(subAt(co, 0x4D414E43 /*CNAM*/)) == 0x01000801 && rd32(subAt(co, 0x41505646 /*FVPA*/)) == 0x00000300);
  CHECK(om && rd32(subAt(om, 0x41544144 /*DATA*/) + 16) == 0x01000800 && rd32(subAt(om, 0x41544144) + 24) == 0x00000200);
  CHECK(om && rd32(subAt(om, 0x41544144) + 32 + 12) == 0x01000801);       // property FormID
  CHECK(ar && ar->payload.keywordFormIDs.size() == 1 && ar->payload.keywordFormIDs[0] == 0x00000200);
  CHECK(fo && fo->fileFormID == 0x00000500);
  CHECK(kw && kw->fileFormID == 0x01000800 && kw->isOwned);
  CHECK(wp && wp->fileFormID == 0x01000801 && !wp->wasCompressed && wp->vcInfo == 0x1234);
  CHECK(wp && wp->payload.keywordFormIDs.size() == 2 && wp->payload.keywordFormIDs[0] == 0x01000800 && wp->payload.keywordFormIDs[1] == 0x00000200);
  if (wp) { // OBTS keyword translated, OMOD include (vanilla) unchanged
    const auto& d = wp->data; size_t o = 0; uint32_t kwInObts = 0, omod = 0, ammo = 0;
    while (o + 6 <= d.size()) { uint32_t s = rd32(&d[o]); uint16_t n; std::memcpy(&n, &d[o+4], 2); o += 6;
      if (s == 0x5354424F /*OBTS*/) { kwInObts = rd32(&d[o+16]); omod = rd32(&d[o+22]); }
      if (s == 0x4D414E44 /*DNAM*/) ammo = rd32(&d[o]);
      o += n; }
    CHECK(kwInObts == 0x01000800); CHECK(omod == 0x00000700); CHECK(ammo == 0x00000300);
  }
  CHECK(ll && ll->fileFormID == 0x00000100 && !ll->isOwned && ll->payload.lvliEntries.size() == 1 && ll->payload.lvliEntries[0].formID == 0x01000801);

  // Stable FormIDs: add a record to WeapMod, recompile: existing IDs unchanged, new one appended.
  SetDataRoots({}); ResetScannerCaches();
  std::string fp1 = ComputeCompileFingerprint();
  write(data / "WeapMod.esp", { tes4(0, fo4),
        grup("KYWD", cat({ rec("KYWD", 0, 0x01000799, sub("EDID", zstr("kwFirst"))), rec("KYWD", 0, 0x01000800, sub("EDID", zstr("kwNew"))) })),
        grup("WEAP", rec("WEAP", 0, 0x01000801, sub("EDID", zstr("WeapNew")))) });
  CHECK(ComputeCompileFingerprint() != fp1);   // a plugin changed
  CHECK(GetLoadOrder().Build());
  SlotDescriptor slot2; std::vector<CSVSlot> routes2; BuildAutoRouting(slot2, routes2, true);
  CompileResult r2 = CompileRoutedPlugins(slot2, routes2, opt);
  SetDataRoots({ CompiledDir() }); ResetScannerCaches();
  ModuleDescriptor w2; scan_plugin_metadata("Dummy_Keywords_01.esp", w2); scan_plugin_records("Dummy_Keywords_01.esp", w2);
  std::map<std::string, uint32_t> ids; for (auto& rr : w2.records) ids[rr.payload.editorName] = rr.fileFormID & 0xFFFFFF;
  CHECK(ids["kwNew"] == 0x800); CHECK(ids["WeapNew"] == 0x801); CHECK(ids["kwFirst"] == 0x805);

  std::cout << (failures ? "FAILURES: " : "ALL COMPILER TESTS PASSED ") << failures << "\n";
  return failures != 0;
}
