#include "pch.h"
#include "config.hpp"
#include "autoroute.hpp"
#include "csv_loader.hpp"
#include "detour_decoder.hpp"
#include "identity.h"
#include "injector.hpp"
#include "loadorder.hpp"
#include "mapping.hpp"
#include "scanner.hpp"
#include "diagnostics.h"
#include "utils.hpp"
#include <zlib.h>
#include <cassert>
#include <iostream>
namespace fs = std::filesystem;

unsigned GetPrivateProfileIntA(const char*, const char* key, int def, const char*) {
    if (std::string(key) == "bEnableDebugLogging") return 1;
    return def;
}
DWORD GetPrivateProfileStringA(const char*, const char*, const char* def, char* out, DWORD n, const char*) {
    std::snprintf(out, n, "%s", def); return (DWORD)std::strlen(out);
}
bool g_consoleActive = false;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::cerr << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } } while (0)

// ---------------- plugin writer ----------------
struct Buf { std::vector<uint8_t> b;
  void u8(uint8_t v){ b.push_back(v);} void u16(uint16_t v){ b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v+2);} 
  void u32(uint32_t v){ b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v+4);} void sig(const char* s){ b.insert(b.end(), s, s+4);} 
  void bytes(const std::vector<uint8_t>& o){ b.insert(b.end(), o.begin(), o.end()); } };
static std::vector<uint8_t> sub(const char* s, const std::vector<uint8_t>& d){ Buf x; x.sig(s); x.u16((uint16_t)d.size()); x.bytes(d); return x.b; }
static std::vector<uint8_t> zstr(const std::string& s){ std::vector<uint8_t> v(s.begin(), s.end()); v.push_back(0); return v; }
static std::vector<uint8_t> rec(const char* type, uint32_t flags, uint32_t formID, std::vector<uint8_t> data, bool compress=false){
  if (compress) { uLongf n = compressBound(data.size()); std::vector<uint8_t> c(n); compress2(c.data(), &n, data.data(), data.size(), 6); c.resize(n);
    Buf p; p.u32((uint32_t)data.size()); p.bytes(c); data = p.b; flags |= 0x40000; }
  Buf x; x.sig(type); x.u32((uint32_t)data.size()); x.u32(flags); x.u32(formID); x.u32(0); x.u16(131); x.u16(0); x.bytes(data); return x.b; }
static std::vector<uint8_t> grup(const char* label, const std::vector<uint8_t>& content, uint32_t type=0){
  Buf x; x.sig("GRUP"); x.u32((uint32_t)content.size()+24); x.sig(label); x.u32(type); x.u32(0); x.u32(0); x.bytes(content); return x.b; }
static std::vector<uint8_t> tes4(uint32_t flags, const std::vector<std::string>& masters){
  Buf d; Buf h; h.u32(0x3F800000); h.u32(0); h.u32(0x800); d.bytes(sub("HEDR", h.b));
  for (auto& m: masters){ d.bytes(sub("MAST", zstr(m))); d.bytes(sub("DATA", std::vector<uint8_t>(8,0))); }
  return rec("TES4", flags, 0, d.b); }
static void write(const fs::path& p, std::vector<std::vector<uint8_t>> parts){ std::ofstream o(p, std::ios::binary); for (auto& x: parts) o.write((const char*)x.data(), x.size()); }
static std::vector<uint8_t> cat(std::vector<std::vector<uint8_t>> parts){ std::vector<uint8_t> r; for (auto& x: parts) r.insert(r.end(), x.begin(), x.end()); return r; }
static std::vector<uint8_t> lvlo(uint16_t lvl, uint32_t id, int16_t cnt){ Buf x; x.u16(lvl); x.u16(0); x.u32(id); x.u16((uint16_t)cnt); x.u8(0); x.u8(0); return x.b; }

int main(int argc, char** argv) {
  fs::path root = argv[1];
  fs::path data = root / "Data";
  fs::create_directories(data / "F4SE" / "Plugins" / "Multiplexer");
  fs::create_directories(root / "AppData" / "Fallout4");

  write(data / "Fallout4.esm", { tes4(0x1, {}) });
  write(data / "Dummy_Weapons_01.esp", { tes4(0, {"Fallout4.esm"}) });
  // ModA.esp: 1 master -> own high byte = 0x01
  write(data / "ModA.esp", { tes4(0, {"Fallout4.esm"}),
     grup("GMST", rec("GMST", 0, 0x01000900, sub("EDID", zstr("fooSetting")))),
     grup("KYWD", rec("KYWD", 0, 0x01000805, sub("EDID", zstr("kwA")))),
     grup("WEAP", cat({ rec("WEAP", 0, 0x01000800, cat({sub("EDID", zstr("WeapA")), sub("KWDA", {5,8,0,1})})),
                        rec("WEAP", 0, 0x01000801, sub("EDID", zstr("WeapB")), true),       // compressed
                        rec("WEAP", 0, 0x00001234, sub("EDID", zstr("VanillaOverride"))),   // override
                        rec("WEAP", 0x20, 0x01000802, {}) })),                               // deleted
     grup("LVLI", rec("LVLI", 0, 0x01000810, cat({ sub("EDID", zstr("LL_A")), sub("LVLO", lvlo(1, 0x01000800, 1)), sub("LVLO", lvlo(5, 0x00004321, 2)) }))) });
  // ModB.esp: has a CELL group -> worldspace
  write(data / "ModB.esp", { tes4(0, {"Fallout4.esm"}),
     grup("WEAP", rec("WEAP", 0, 0x01000800, {})),
     grup("CELL", grup("\0\0\0\0", rec("CELL", 0, 0x01000801, {}), 2)) });
  // ModC.esp flagged ESL (0x200) -> light
  write(data / "ModC.esp", { tes4(0x200, {"Fallout4.esm"}), grup("ARMO", rec("ARMO", 0, 0x01000801, {})) });
  // ModE.esl (light by extension), ModD inactive
  write(data / "ModE.esl", { tes4(0, {"Fallout4.esm"}), grup("KYWD", rec("KYWD", 0, 0x01000802, {})) });
  write(data / "ModD.esp", { tes4(0, {"Fallout4.esm"}), grup("WEAP", rec("WEAP", 0, 0x01000800, {})) });
  write(data / "ModMaster.esp", { tes4(0x1, {"Fallout4.esm"}) }); // ESM-flagged .esp, listed last -> sorts before ESPs

  { std::ofstream o(root / "AppData" / "Fallout4" / "plugins.txt");
    o << "# comment\n*ModA.esp\n*ModB.esp\n*ModC.esp\nModD.esp\n*ModE.esl\n*Dummy_Weapons_01.esp\n*ModMaster.esp\n"; }
  { std::ofstream o(data / "F4SE" / "Plugins" / "Multiplexer" / "loadorder_mapped_filtered_clean.csv");
    o << "\"DummySlot\",\"Virtual_ID\",\"Category\",\"Mods\"\n"
      << "\"Dummy_Weapons_01.esp\",\"1001\",\"Weapons\",\"ModA.esp, ModB.esp, ModC.esp, ModE.esl, ModD.esp\"\n"; }
  { std::ofstream o(data / "F4SE" / "Plugins" / "Multiplexer" / "slot.cfg");
    o << "fileIndex = 0xF0\nmodules = ModA.esp,ModB.esp,ModC.esp,ModD.esp,ModE.esl,moda.esp\n\n[Slots]\nModA.esp=Dummy_Weapons_01.esp\n\n[Aliases]\nModA.esp=Dummy_Weapons_01.esp\n\n[Modules]\n[Module]\nFile=Dummy_Weapons_01.esp\nEnabled=1\n"; }
  { std::ofstream o(data / "F4SE" / "Plugins" / "Multiplexer" / "protected_plugins.json");
    o << "{ \"_comment\": \"see readme.txt\", \"protected\": [\"Prot.esp\"], \"reason\": \"needed by x.dll\" }"; }

  // ---- split_csv_line
  auto f = split_csv_line("\"a\",\"1\",\"W\",\"x.esp, y \"\"q\"\".esp\"");
  CHECK(f.size() == 4); CHECK(f[3] == "x.esp, y \"q\".esp");

  LoadConfig();
  CHECK(IsPluginProtected("PROT.esp"));
  CHECK(!IsPluginProtected("readme.txt"));
  CHECK(!IsPluginProtected("needed by x.dll"));
  Identity_Initialize();
  Diagnostics_Initialize();

  CHECK(GetLoadOrder().Build());
  GetLoadOrder().DumpToLog();
  auto* fo4 = GetLoadOrder().Find("fallout4.esm"); CHECK(fo4 && fo4->fileIndex == 0x00);
  auto* mm = GetLoadOrder().Find("ModMaster.esp"); CHECK(mm && mm->fileIndex == 0x01);
  auto* a = GetLoadOrder().Find("ModA.esp"); CHECK(a && a->fileIndex == 0x02 && !a->isLight);
  auto* b = GetLoadOrder().Find("ModB.esp"); CHECK(b && b->fileIndex == 0x03);
  auto* c = GetLoadOrder().Find("ModC.esp"); CHECK(c && c->isLight && c->lightIndex == 1);
  auto* e = GetLoadOrder().Find("ModE.esl"); CHECK(e && e->isLight && e->isMaster && e->lightIndex == 0);
  CHECK(GetLoadOrder().Find("ModD.esp") == nullptr);
  auto* d = GetLoadOrder().Find("Dummy_Weapons_01.esp"); CHECK(d && d->fileIndex == 0x04);
  // ModE.esl is a master -> it sorts before ESPs, but light index order follows sorted order
  CHECK(GetLoadOrder().FileToRuntimeFormID(*a, 0x00001234) == 0x00001234);
  CHECK(GetLoadOrder().FileToRuntimeFormID(*a, 0x01000800) == 0x02000800);
  CHECK(GetLoadOrder().FileToRuntimeFormID(*c, 0x01000801) == 0xFE001801);

  std::vector<CSVSlot> csv;
  CHECK(load_csv_slots(g_csvPath, csv));
  CHECK(csv.size() == 1 && csv[0].sourceMods.size() == 5 && csv[0].virtualID == 1001 && csv[0].category == "Weapons");

  SlotDescriptor slot;
  CHECK(load_slot_config(slot));
  CHECK(slot.fileIndex == 0xF0);
  CHECK(slot.modules.size() == 5); // duplicate 'moda.esp' dropped

  prepare_modules(slot, csv);
  build_form_maps(slot);
  InitInjectionContext(slot, slot.modules);

  auto& mA = slot.modules[0]; auto& mB = slot.modules[1]; auto& mC = slot.modules[2]; auto& mD = slot.modules[3]; auto& mE = slot.modules[4];
  CHECK(mA.isActive && mA.originalFileIndex == 0x02 && mA.targetFileIndex == 0x04);
  CHECK(mA.records.size() == 5);           // KYWD + 3 WEAP (deleted skipped) + LVLI; GMST not wanted
  CHECK(mA.overrideCount == 1);
  CHECK(mA.compressedCount == 1);
  CHECK(mA.formIdMap.size() == 4);
  CHECK(!mA.containsWorldspace);
  CHECK(mB.containsWorldspace && mB.formIdMap.empty());
  CHECK(mC.isESL && mC.eslSlot == 1 && mC.formIdMap.size() == 1);
  CHECK(mE.isESL && mE.eslSlot == 0 && mE.formIdMap.size() == 1);
  CHECK(!mD.isActive && mD.formIdMap.empty());

  // LVLO parsed with FO4 layout
  const RawRecord* ll = nullptr; for (auto& r : mA.records) if (r.payload.editorName == "LL_A") ll = &r;
  CHECK(ll && ll->payload.lvliEntries.size() == 2 && ll->payload.lvliEntries[0].formID == 0x01000800 && ll->payload.lvliEntries[0].level == 1 && ll->payload.lvliEntries[1].count == 2);
  const RawRecord* wb = nullptr; for (auto& r : mA.records) if (r.payload.editorName == "WeapB") wb = &r;
  CHECK(wb && wb->wasCompressed);

  // Rewrite table: KYWD 805 -> 0x800, WEAP 800 -> 0x801, 801 -> 0x802, LVLI 810 -> 0x803 (file order), then ModC, ModE
  CHECK(GetRewriteTableSize() == 6);
  CHECK(ResolveAndRewriteFormID(0x02000805) == 0x04000800);
  CHECK(ResolveAndRewriteFormID(0x02000800) == 0x04000801);
  CHECK(ResolveAndRewriteFormID(0x02000801) == 0x04000802);
  CHECK(ResolveAndRewriteFormID(0x02000810) == 0x04000803);
  CHECK(ResolveAndRewriteFormID(0xFE001801) == 0x04000804);
  CHECK(ResolveAndRewriteFormID(0xFE000802) == 0x04000805);
  CHECK(ResolveAndRewriteFormID(0x00001234) == 0x00001234);  // vanilla untouched (old code rewrote index 00!)
  CHECK(ResolveAndRewriteFormID(0x00000800) == 0x00000800);
  CHECK(ResolveAndRewriteFormID(0x03000800) == 0x03000800);  // worldspace module untouched

  CHECK(inject_records(slot, csv));

  // ---- automatic routing (no CSV / slot.cfg)
  {
    SlotDescriptor s2; std::vector<CSVSlot> c2;
    AutoRouteSummary sum = BuildAutoRouting(s2, c2);
    CHECK(sum.considered == 5);          // ModMaster, ModA, ModB, ModC, ModE (not Fallout4.esm, not the dummy)
    CHECK(sum.activeDummies == 1);
    CHECK(sum.routed == 1);              // ModA -> Weapons
    CHECK(sum.worldspace == 1);          // ModB
    CHECK(sum.nothingToMap == 1);        // ModMaster (no records)
    CHECK(sum.noDummyAvailable == 2);    // ModC (Armor), ModE (Keywords): no dummy of that category enabled
    CHECK(c2.size() == 1 && c2[0].dummyPlugin == "Dummy_Weapons_01.esp" && c2[0].sourceMods.size() == 1 && c2[0].sourceMods[0] == "ModA.esp");
    CHECK(s2.modules.size() == 2);       // ModA + ModB (listed for SkippedModules.txt)
    prepare_modules(s2, c2);
    build_form_maps(s2);
    InitInjectionContext(s2, s2.modules);
    CHECK(GetRewriteTableSize() == 4);
    CHECK(ResolveAndRewriteFormID(0x02000800) == 0x04000801);
    CHECK(ResolveAndRewriteFormID(0xFE001801) == 0xFE001801); // ModC not routed now
    CHECK(IsDummyPlugin("dummy_armor_05.ESP"));
  }
  Diagnostics_Finalize();

  // ---- x64 decoder
  using Detour::DecodeInstruction; Detour::DecodedInsn in;
  auto dec = [&](std::vector<uint8_t> v) { v.resize(32, 0xCC); return DecodeInstruction(v.data(), v.size(), in) ? (int)in.length : -1; };
  CHECK(dec({0x48,0x89,0x5C,0x24,0x08}) == 5);       // mov [rsp+8], rbx
  CHECK(dec({0x40,0x53}) == 2);                      // push rbx (REX)
  CHECK(dec({0x48,0x83,0xEC,0x20}) == 4);            // sub rsp, 20h
  CHECK(dec({0x48,0x81,0xEC,0x00,0x01,0,0}) == 7);   // sub rsp, 100h
  CHECK(dec({0x48,0x8B,0xC4}) == 3);                 // mov rax, rsp
  CHECK(dec({0x4C,0x8B,0xDC}) == 3);                 // mov r11, rsp
  CHECK(dec({0x57}) == 1);
  CHECK(dec({0x48,0x8B,0x05,1,2,3,4}) == 7 && in.ripDispOffset == 3); // mov rax, [rip+x]
  CHECK(dec({0x8B,0xC1}) == 2);                      // mov eax, ecx
  CHECK(dec({0x0F,0x29,0x74,0x24,0x20}) == 5);       // movaps [rsp+20h], xmm6
  CHECK(dec({0x48,0xB8,1,2,3,4,5,6,7,8}) == 10);     // mov rax, imm64
  CHECK(dec({0x66,0x89,0x44,0x24,0x10}) == 5);       // mov [rsp+10h], ax
  CHECK(dec({0xF7,0xC1,1,0,0,0}) == 6);              // test ecx, 1
  CHECK(dec({0xF7,0xD9}) == 2);                      // neg ecx
  CHECK(dec({0x8B,0x04,0x25,1,2,3,4}) == 7);         // mov eax, [disp32] (SIB no base)
  CHECK(dec({0xE9,1,2,3,4}) == 5 && in.isJmpRel32 && in.isTerminal);
  CHECK(dec({0xFF,0x25,0,0,0,0}) == 6 && in.isTerminal && in.ripDispOffset == 2);
  CHECK(dec({0xE8,1,2,3,4}) == -1);                  // call rejected
  CHECK(dec({0xEB,0x05}) == -1);                     // short jmp rejected
  CHECK(dec({0xC3}) == -1);
  CHECK(dec({0xCC}) == -1);
  CHECK(dec({0x0F,0x84,1,2,3,4}) == -1);             // jcc rel32 rejected
  CHECK(dec({0xFF,0x15,1,2,3,4}) == -1);             // call [rip] rejected

  std::cout << (failures ? "FAILURES: " : "ALL TESTS PASSED ") << failures << "\n";
  return failures != 0;
}
