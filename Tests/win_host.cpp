// Stand-in for Fallout4.exe: loads the DLL like F4SE, then opens files through its own kernel32 imports.
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <cstring>
#include "f4se_abi.hpp"
using namespace f4se_abi;
static F4SEMessagingInterface::EventCallback g_cb = nullptr;
static bool Reg(PluginHandle, const char*, F4SEMessagingInterface::EventCallback cb) { g_cb = cb; return true; }
static F4SEMessagingInterface g_msg{ 1, &Reg, nullptr };
static void* QI(std::uint32_t id) { return id == kInterfaceMessaging ? &g_msg : nullptr; }
static PluginHandle GH() { return 1; }

// Stand-in for the game's INI setting object (vtable, value, name - the layout the
// archive-list supply looks for), in this executable's writable data.
struct Setting { void* vtable; char* value; const char* name; };
static Setting g_archiveSetting = { nullptr, nullptr, "sResourceArchiveList2:Archive" };
static std::string ReadAll(const wchar_t* path) {
  HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return "<open failed>";
  std::string s; char buf[4096]; DWORD n = 0;
  while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n) s.append(buf, n);
  CloseHandle(h); return s;
}
int main(int argc, char** argv) {
  wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring root(exe); root = root.substr(0, root.find_last_of(L'\\'));
  SetEnvironmentVariableW(L"LOCALAPPDATA", (root + L"\\AppData").c_str());
  HMODULE dll = LoadLibraryW((root + L"\\Data\\F4SE\\Plugins\\aSWMultiplexer.dll").c_str());
  if (!dll) { std::printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
  auto query = (bool(*)(const F4SEInterface*, PluginInfo*))GetProcAddress(dll, "F4SEPlugin_Query");
  auto load = (bool(*)(const F4SEInterface*))GetProcAddress(dll, "F4SEPlugin_Load");
  F4SEInterface f{ 0x0060170, kRuntime_1_10_163, 0, 0, &QI, &GH, nullptr };
  PluginInfo info{};
  std::printf("query=%d load=%d\n", query(&f, &info), load(&f));

  // What the game would see:
  std::string dummy = ReadAll(L"Data\\Dummy_Weapons_01.esp");
  std::string onDisk; { FILE* fp = _wfopen((root + L"\\Data\\Dummy_Weapons_01.esp").c_str(), L"rb"); char b[4096]; size_t n; while (fp && (n = fread(b,1,sizeof b,fp))) onDisk.append(b,n); if (fp) fclose(fp); }
  std::printf("Data\\Dummy_Weapons_01.esp via game imports: %zu bytes (file on disk: %zu bytes)\n", dummy.size(), onDisk.size());
  std::printf("contains WeapNew: %s\n", dummy.find("WeapNew") != std::string::npos ? "yes" : "no");
  std::string pt = ReadAll((root + L"\\AppData\\Fallout4\\plugins.txt").c_str());
  std::printf("--- plugins.txt as served ---\n%s-----------------------------\n", pt.c_str());
  // The game reads its archive list (Fallout4Custom.ini) into a 1,024-byte buffer and keeps a copy.
  char list[1024];
  wchar_t docs[MAX_PATH]; std::string custom;
  if (GetEnvironmentVariableW(L"USERPROFILE", docs, MAX_PATH)) {
    char b[MAX_PATH * 3]; WideCharToMultiByte(CP_UTF8, 0, docs, -1, b, sizeof b, nullptr, nullptr);
    custom = std::string(b) + "\\Documents\\My Games\\Fallout4\\Fallout4Custom.ini";
  }
  DWORD n = GetPrivateProfileStringA("Archive", "sResourceArchiveList2", "Fallout4 - Animations.ba2", list, sizeof list, custom.c_str());
  std::printf("sResourceArchiveList2 as read by the game (%lu characters)\n", n);
  g_archiveSetting.value = _strdup(list);
  // The game opens its first archive: the plugin supplies the full list to the setting.
  HANDLE ba2 = CreateFileW(L"Data\\Fallout4 - Startup.ba2", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (ba2 != INVALID_HANDLE_VALUE) CloseHandle(ba2);
  std::printf("archive list setting after the first archive opened: %zu characters%s\n", std::strlen(g_archiveSetting.value),
              std::strlen(g_archiveSetting.value) > n ? " (full list supplied)" : "");
  bool ready = true; F4SEMessagingInterface::Message m{ "F4SE", F4SEMessagingInterface::kGameDataReady, 1, &ready };
  if (g_cb) g_cb(&m);
  std::printf("after game data ready: %zu characters (original value restored)\n", std::strlen(g_archiveSetting.value));
  return 0;
}
