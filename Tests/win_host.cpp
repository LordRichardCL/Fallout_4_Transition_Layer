// Stand-in for Fallout4.exe: loads the DLL like F4SE, then opens files through its own kernel32 imports.
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include "f4se_abi.hpp"
using namespace f4se_abi;
static F4SEMessagingInterface::EventCallback g_cb = nullptr;
static bool Reg(PluginHandle, const char*, F4SEMessagingInterface::EventCallback cb) { g_cb = cb; return true; }
static F4SEMessagingInterface g_msg{ 1, &Reg, nullptr };
static void* QI(std::uint32_t id) { return id == kInterfaceMessaging ? &g_msg : nullptr; }
static PluginHandle GH() { return 1; }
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
  char list[1024];
  DWORD n = GetPrivateProfileStringA("Archive", "sResourceArchiveList2", "Fallout4 - Animations.ba2", list, sizeof list, (std::string(argv[0]) + ".ini").c_str());
  std::printf("sResourceArchiveList2 as served (%lu): %s\n", n, list);
  bool ready = true; F4SEMessagingInterface::Message m{ "F4SE", F4SEMessagingInterface::kGameDataReady, 1, &ready };
  if (g_cb) g_cb(&m);
  return 0;
}
