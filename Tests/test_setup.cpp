#include "pch.h"
#include "autoroute.hpp"
#include "compiler.hpp"
#include "config.hpp"
#include "setup.hpp"
#include "utils.hpp"
#include <zlib.h>
#include <iostream>
#include <sstream>
#include <map>
namespace fs = std::filesystem;
unsigned GetPrivateProfileIntA(const char*, const char*, int def, const char*) { return def; }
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
static uint32_t rd32(const uint8_t* p){ uint32_t v; std::memcpy(&v, p, 4); return v; }


static void text(const fs::path& p, const std::string& s) { fs::create_directories(p.parent_path()); std::ofstream o(p, std::ios::binary); o << s; }
static std::string slurp(const fs::path& p) { std::ifstream i(p, std::ios::binary); std::stringstream ss; ss << i.rdbuf(); return ss.str(); }
static size_t count(const std::string& s, const std::string& n) { size_t c = 0; for (size_t p = s.find(n); p != std::string::npos; p = s.find(n, p + 1)) ++c; return c; }

int main(int, char** argv) {
  fs::path root = argv[1], data = root / "Data", docs = root / "Documents" / "My Games" / "Fallout4", app = root / "AppData" / "Fallout4";
  fs::create_directories(data / "F4SE" / "Plugins" / "Multiplexer");
  const std::vector<std::string> fo4{"Fallout4.esm"};
  write(data / "Fallout4.esm", { tes4(1, {}), grup("LVLI", rec("LVLI", 0, 0x100, {})) });
  write(data / "Dummy_Weapons_01.esp", { tes4(0, fo4) });
  write(data / "Dummy_LeveledLists_01.esp", { tes4(0, fo4) });
  const size_t emptyDummySize = fs::file_size(data / "Dummy_Weapons_01.esp");
  write(data / "WeapMod.esp", { tes4(0, fo4), grup("WEAP", rec("WEAP", 0, 0x01000800, sub("EDID", zstr("WeapNew")))) });
  write(data / "WeapMod - Main.ba2", { {1} });
  write(data / "Quest.esp", { tes4(0, fo4), grup("QUST", rec("QUST", 0, 0x01000800, {})) });
  write(data / "LvlPatch.esp", { tes4(0, fo4), grup("LVLI", rec("LVLI", 0, 0x100, sub("EDID", zstr("LvlPatch")))) });
  const std::string originalTxt = "# This file is used by Fallout4 to keep track of your downloaded content.\r\n*WeapMod.esp\r\n*Quest.esp\r\n*LvlPatch.esp\r\n";
  text(app / "plugins.txt", originalTxt);
  text(docs / "Fallout4.ini", "[Archive]\nsResourceArchiveList2=Fallout4 - Animations.ba2\n");

  SetupPaths p;
  p.pluginsTxt = app / "plugins.txt"; p.loadorderTxt = app / "loadorder.txt";
  p.customIni = docs / "Fallout4Custom.ini"; p.baseIni = docs / "Fallout4.ini";
  p.pluginTargetDir = data; p.cccFile = root / "Fallout4.ccc";

  LoadConfig();
  CHECK(CheckSetup(p).need == SetupNeed::NotDone);

  // ---- 1. Runtime fallback: first launch performs the setup
  SetupOutcome o = RunSetup(p, "Runtime", "1.3.0");
  CHECK(o.ok && o.installed);
  CHECK(o.compile.compiledPlugins.size() == 2 && o.compile.compiledPlugins[0] == "WeapMod.esp");
  CHECK(slurp(data / "Dummy_Weapons_01.esp").find("WeapNew") != std::string::npos);
  CHECK(fs::exists(data / "F4SE/Plugins/Multiplexer/Backup/Dummy_Weapons_01.esp"));
  CHECK(slurp(data / "F4SE/Plugins/Multiplexer/Backup/plugins.txt.original") == originalTxt);
  std::string txt = slurp(p.pluginsTxt);
  std::cout << txt;
  CHECK(txt == "# This file is used by Fallout4 to keep track of your downloaded content.\r\nWeapMod.esp\r\n*Quest.esp\r\nLvlPatch.esp\r\n*Dummy_Weapons_01.esp\r\n");
  CHECK(slurp(p.loadorderTxt) == "WeapMod.esp\r\nQuest.esp\r\nLvlPatch.esp\r\nDummy_Weapons_01.esp\r\n");
  CHECK(ReadIniValue(p.customIni, "Archive", "sResourceArchiveList2") == "Fallout4 - Animations.ba2, WeapMod - Main.ba2");
  CHECK(slurp(data / "F4SE/Plugins/Multiplexer/loadorder_mapped_filtered_clean.csv").find("\"Dummy_Weapons_01.esp\",\"1001\",\"Weapons\",\"WeapMod.esp, LvlPatch.esp\"") != std::string::npos);
  SetupState st = LoadSetupState();
  CHECK(st.completed && st.version == kSetupVersion && st.method == "Runtime" && !st.fingerprint.empty());
  CHECK(st.assignments["weapmod.esp"] == "Dummy_Weapons_01.esp" && st.leftCompiledSet.empty());

  // ---- 2. Next launch: nothing to do
  CHECK(CheckSetup(p).need == SetupNeed::None);
  CHECK(CheckSetup(p, false).need == SetupNeed::None);

  // ---- 3. A mod manager writes its own plugins.txt back -> detected, set up again, nothing duplicated
  text(app / "plugins.txt", originalTxt);
  SetupCheck c = CheckSetup(p);
  CHECK(c.need == SetupNeed::InstallReverted); std::cout << "  reverted: " << c.detail << "\n";
  o = RunSetup(p, "Runtime", "1.3.0");
  CHECK(o.installed && CheckSetup(p).need == SetupNeed::None);
  CHECK(count(ReadIniValue(p.customIni, "Archive", "sResourceArchiveList2"), "WeapMod - Main.ba2") == 1);
  CHECK(slurp(p.pluginsTxt) == txt);

  // ---- 4. The mod list changes -> rebuild; WeapMod (off in plugins.txt now) is still compiled
  write(data / "Quest.esp", { tes4(0, fo4), grup("QUST", cat({ rec("QUST", 0, 0x01000800, {}), rec("QUST", 0, 0x01000801, {}) })) });
  CHECK(CheckSetup(p).need == SetupNeed::ModsChanged);
  o = RunSetup(p, "CSV Builder", "1.3.0");
  CHECK(o.installed && o.compile.compiledPlugins.size() == 2);
  CHECK(LoadSetupState().method == "CSV Builder" && CheckSetup(p).need == SetupNeed::None);

  // ---- 5. A mod update with a newer setup version -> rebuild
  WriteIniValue(SetupStateFile(), "Setup", "Version", "0");
  CHECK(CheckSetup(p).need == SetupNeed::VersionChanged);
  o = RunSetup(p, "Runtime", "1.3.0");
  CHECK(CheckSetup(p).need == SetupNeed::None);

  // ---- 6. Protecting the compiled plugin -> it is switched back on, dummy restored
  text(data / "F4SE/Plugins/Multiplexer/protected_plugins.json", "{\"protected\":[\"WeapMod.esp\"]}");
  LoadProtectedPluginWhitelist();
  CHECK(CheckSetup(p).need == SetupNeed::ModsChanged);
  o = RunSetup(p, "Runtime", "1.3.0");
  CHECK(o.installed && o.compile.compiledPlugins.empty());   // LvlPatch alone would free no slot
  CHECK(o.leftCompiledSet.size() == 2 && LoadSetupState().leftCompiledSet.size() == 2);
  std::cout << "  left: " << o.leftCompiledSet[0] << " / " << o.leftCompiledSet[1] << "\n";
  CHECK(slurp(p.pluginsTxt) == "# This file is used by Fallout4 to keep track of your downloaded content.\r\n*WeapMod.esp\r\n*Quest.esp\r\n*LvlPatch.esp\r\nDummy_Weapons_01.esp\r\n");
  CHECK(fs::file_size(data / "Dummy_Weapons_01.esp") == emptyDummySize);
  CHECK(!fs::exists(data / "F4SE/Plugins/Multiplexer/Backup/Dummy_Weapons_01.esp"));
  bool found = true; ReadIniValue(p.customIni, "Archive", "sResourceArchiveList2", &found);
  CHECK(!found);   // the key was not in Fallout4Custom.ini before setup
  CHECK(CheckSetup(p).need == SetupNeed::None);
  fs::remove(data / "F4SE/Plugins/Multiplexer/protected_plugins.json");
  LoadProtectedPluginWhitelist();

  // ---- 6b. A long archive list is written in full (the plugin supplies it in game)
  text(docs / "Fallout4Custom.ini", "[Archive]\nsResourceArchiveList2=" + std::string(1010, 'x') + "\n");
  o = RunSetup(p, "Runtime", "1.3.0");
  CHECK(o.installed && o.compile.compiledPlugins.size() == 2);
  CHECK(o.fullArchiveList.size() > 1023 && o.fullArchiveList.find("WeapMod - Main.ba2") != std::string::npos);
  g_extendArchiveList = false;   // without the runtime supply the list must fit
  CHECK(CheckSetup(p).need == SetupNeed::ModsChanged);
  o = RunSetup(p, "Runtime", "1.3.0");
  bool weapStays = false; for (auto& pe : o.compile.plan) if (pe.plugin == "WeapMod.esp" && !pe.compiled) weapStays = pe.reason.find("1,023") != std::string::npos;
  CHECK(weapStays);
  g_extendArchiveList = true;
  text(docs / "Fallout4Custom.ini", "");

  // ---- 7. Restore: everything back, and the runtime does not set up again by itself
  o = RunSetup(p, "CSV Builder", "1.3.0");
  CHECK(o.installed && o.compile.compiledPlugins.size() == 2);
  CHECK(RestoreSetup(p).empty());
  CHECK(slurp(p.pluginsTxt) == "# This file is used by Fallout4 to keep track of your downloaded content.\r\n*WeapMod.esp\r\n*Quest.esp\r\n*LvlPatch.esp\r\nDummy_Weapons_01.esp\r\n");
  CHECK(fs::file_size(data / "Dummy_Weapons_01.esp") == emptyDummySize);
  ReadIniValue(p.customIni, "Archive", "sResourceArchiveList2", &found);
  CHECK(!found);
  CHECK(CheckSetup(p).need == SetupNeed::Suspended);

  std::cout << (failures ? "FAILURES: " : "ALL SETUP TESTS PASSED ") << failures << "\n";
  return failures != 0;
}
