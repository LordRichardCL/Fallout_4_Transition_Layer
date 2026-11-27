#include "pch.h"
#include "builder.hpp"
#include "setup.hpp"
#include "config.hpp"
#include "csv_loader.hpp"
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
int main(int, char** argv) {
  fs::path root = argv[1];
  fs::path game = root / "Game", inst = root / "LocalAppData" / "ModOrganizer" / "Fallout 4", mods = inst / "mods";
  const std::vector<std::string> fo4{"Fallout4.esm"};
  fs::create_directories(game / "Data"); fs::create_directories(inst / "overwrite");
  write(game / "Data" / "Fallout4.esm", { tes4(1, {}), grup("KYWD", rec("KYWD", 0, 0x200, {})) });
  fs::create_directories(mods / "aSWMultiplexer"); write(mods / "aSWMultiplexer" / "Dummy_Weapons_01.esp", { tes4(0, fo4) });
  write(mods / "aSWMultiplexer" / "Dummy_Armor_01.esp", { tes4(0, fo4) });
  fs::create_directories(mods / "Weapon Mod"); write(mods / "Weapon Mod" / "WeapMod.esp", { tes4(0, fo4), grup("WEAP", rec("WEAP", 0, 0x01000800, sub("EDID", zstr("W")))) });
  write(mods / "Weapon Mod" / "WeapMod - Main.ba2", { {1} });
  fs::create_directories(mods / "Lvl Patch"); write(mods / "Lvl Patch" / "LvlPatch.esp", { tes4(0, fo4), grup("KYWD", rec("KYWD", 0, 0x200, sub("EDID", zstr("kwEdit")))) });
  fs::create_directories(mods / "Armor"); write(mods / "Armor" / "ArmorMod.esp", { tes4(0, fo4), grup("ARMO", rec("ARMO", 0, 0x01000800, {})) });
  fs::create_directories(mods / "Armor Fix"); write(mods / "Armor Fix" / "ArmorMod.esp", { tes4(0, fo4), grup("ARMO", rec("ARMO", 0, 0x01000800, {})), grup("QUST", rec("QUST", 0, 0x01000801, {})) });
  fs::create_directories(mods / "Disabled Mod"); write(mods / "Disabled Mod" / "Dummy_Armor_01.esp", { tes4(0x200, fo4) });  // ESL-flagged copy would be rejected if it won
  text(inst / "ModOrganizer.ini", "[General]\ngameName=Fallout 4\ngamePath=@ByteArray(" + game.string() + ")\nselected_profile=@ByteArray(Default)\n\n[Settings]\nlanguage=en\n");
  fs::path prof = inst / "profiles" / "Default";
  text(prof / "modlist.txt", "# This file was automatically generated by Mod Organizer.\n+Armor Fix\n-Disabled Mod\n+Armor\n+Weapon Mod\n+Lvl Patch\n+Separator_separator\n+aSWMultiplexer\n*DLC: Automatron\n");
  text(prof / "plugins.txt", "# comment\n*WeapMod.esp\n*ArmorMod.esp\n*LvlPatch.esp\n");
  text(prof / "settings.ini", "[General]\nLocalSettings=true\n");
  text(prof / "Fallout4Custom.ini", "[Archive]\nsResourceArchiveList2=" + std::string(1010, 'x') + "\n");
  text(inst / "profiles" / "Other" / "modlist.txt", "");

  CHECK(mo2::DecodeValue("@ByteArray(C:\\\\Games\\\\Fallout 4)") == "C:\\Games\\Fallout 4");
  auto insts = mo2::FindInstances(root / "LocalAppData");
  CHECK(insts.size() == 1 && insts[0].name == "Fallout 4");
  mo2::Setup setup; CHECK(mo2::Load(inst, setup).empty());
  CHECK(setup.profiles.size() == 2 && setup.selectedProfile == "Default" && setup.gamePath == game);
  auto rootsV = mo2::DataRoots(setup, "Default");
  CHECK(rootsV.size() == 7 && rootsV[0] == setup.overwritePath && rootsV[1].filename() == "Armor Fix" && rootsV.back() == game / "Data");
  CHECK(mo2::ProfileIniDir(setup, "Default") == prof);

  builder::Config cfg; cfg.kind = builder::InstallKind::ModOrganizer2; cfg.mo2Instance = inst; cfg.localAppData = root / "LocalAppData";
  g_extendArchiveList = false;   // first: only the 1,023 characters the game reads itself
  builder::Preview pv = builder::RunPreview(cfg);
  CHECK(pv.ok); if (!pv.ok) std::cerr << pv.error << "\n";
  CHECK(pv.outputDir == inst / "overwrite" / "F4SE" / "Plugins" / "Multiplexer");
  CHECK(pv.archiveBudget == 13);
  std::map<std::string, builder::Row> rows; for (auto& r : pv.rows) { rows[r.plugin] = r; std::cout << "  " << r.index << " " << r.plugin << " [" << r.category << "] -> " << r.dummy << " : " << r.reason << "\n"; }
  CHECK(rows["WeapMod.esp"].status == builder::Status::Stays && rows["WeapMod.esp"].reason.find("archive") != std::string::npos);
  CHECK(rows["ArmorMod.esp"].status == builder::Status::Stays && rows["ArmorMod.esp"].reason.find("QUST") != std::string::npos);
  CHECK(rows["Fallout4.esm"].status == builder::Status::NotRouted);
  CHECK(pv.dummiesInstalled == 2);  // the Disabled Mod's ESL copy did not win
  g_extendArchiveList = true;       // default: the plugin supplies the full list in game
  pv = builder::RunPreview(cfg);
  CHECK(pv.archiveBudget == static_cast<std::size_t>(-1) && pv.compiled == 2);

  text(prof / "Fallout4Custom.ini", "[Archive]\nsResourceArchiveList2=Fallout4 - Animations.ba2\n");
  pv = builder::RunPreview(cfg);
  CHECK(pv.compiled == 2 && pv.compiledFull == 2 && pv.dummiesUsed == 1);
  CHECK(builder::SetProtected(pv, "WeapMod.esp", true).empty());
  pv = builder::RunPreview(cfg);
  for (auto& r : pv.rows) if (r.plugin == "WeapMod.esp") { CHECK(r.isProtected); CHECK(r.status == builder::Status::NotRouted); CHECK(r.reason.find("protected") != std::string::npos); }
  CHECK(builder::SetProtected(pv, "WeapMod.esp", false).empty());
  pv = builder::RunPreview(cfg);
  CHECK(pv.compiled == 2);

  // ---- Apply setup (preferred workflow) on the MO2 profile
  builder::ApplyResult ar = builder::ApplySetup(cfg);
  CHECK(ar.ok); if (!ar.ok) std::cerr << ar.error << "\n";
  std::ifstream pt(prof / "plugins.txt"); std::stringstream pts; pts << pt.rdbuf();
  std::cout << pts.str();
  CHECK(pts.str() == "# comment\r\nWeapMod.esp\r\n*ArmorMod.esp\r\nLvlPatch.esp\r\n*Dummy_Armor_01.esp\r\n");
  CHECK(fs::exists(prof / "loadorder.txt"));
  CHECK(fs::exists(inst / "overwrite" / "Dummy_Armor_01.esp"));                   // compiled copy wins over the mod's empty one
  CHECK(fs::file_size(mods / "aSWMultiplexer" / "Dummy_Armor_01.esp") < 200);     // the mod itself is untouched
  CHECK(ReadIniValue(prof / "Fallout4Custom.ini", "Archive", "sResourceArchiveList2") == "Fallout4 - Animations.ba2, WeapMod - Main.ba2");
  CHECK(fs::exists(pv.outputDir / "setup_state.ini") && fs::exists(pv.outputDir / "loadorder_mapped_filtered_clean.csv"));
  std::string err;
  SetupCheck status = builder::CurrentSetupStatus(cfg, err);
  CHECK(status.need == SetupNeed::None && status.state.method == "CSV Builder");
  pv = builder::RunPreview(cfg);     // after setup the preview still shows the same plan
  CHECK(pv.compiled == 2 && pv.setup.need == SetupNeed::None && pv.wouldLeave.empty());

  // What the game sees at launch through MO2's virtual Data folder: setup complete, nothing to do.
  SetupPaths gamePaths = builder::ResolveSetupPaths(cfg, err);
  CHECK(CheckSetup(gamePaths).need == SetupNeed::None);

  // ---- Restore original
  CHECK(builder::RestoreOriginal(cfg).empty());
  std::ifstream pt2(prof / "plugins.txt"); std::stringstream pts2; pts2 << pt2.rdbuf();
  CHECK(pts2.str() == "# comment\r\n*WeapMod.esp\r\n*ArmorMod.esp\r\n*LvlPatch.esp\r\nDummy_Armor_01.esp\r\n");
  CHECK(!fs::exists(inst / "overwrite" / "Dummy_Armor_01.esp"));
  CHECK(ReadIniValue(prof / "Fallout4Custom.ini", "Archive", "sResourceArchiveList2") == "Fallout4 - Animations.ba2");
  CHECK(builder::CurrentSetupStatus(cfg, err).need == SetupNeed::Suspended);

  // Standalone install
  builder::Config sc; sc.kind = builder::InstallKind::Standalone; sc.gamePath = game; sc.localAppData = root / "LocalAppData";
  builder::Preview sp = builder::RunPreview(sc);
  CHECK(!sp.ok && sp.error.find("plugins.txt") != std::string::npos);

  std::cout << (failures ? "FAILURES: " : "ALL BUILDER TESTS PASSED ") << failures << "\n";
  return failures != 0;
}
