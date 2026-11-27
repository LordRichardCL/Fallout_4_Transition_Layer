#pragma once
// Minimal Win32 shim for Linux syntax/functional testing ONLY.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cwchar>
#include <string>
#include <strings.h>
#include <sys/mman.h>
typedef uint32_t DWORD; typedef uint16_t WORD; typedef uint8_t BYTE; typedef int BOOL; typedef long LONG;
typedef void* HMODULE; typedef void* HWND; typedef void* HMENU; typedef void* HANDLE;
typedef const wchar_t* LPCWSTR; typedef size_t SIZE_T; typedef uint64_t ULONGLONG;
#define MAX_PATH 260
#define FALSE 0
#define TRUE 1
#define SC_CLOSE 0xF060
#define MF_BYCOMMAND 0
#define MEM_FREE 0x10000
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define PAGE_EXECUTE_READWRITE 0x40
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 4
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 2
#define IMAGE_DOS_SIGNATURE 0x5A4D
#define IMAGE_NT_SIGNATURE 0x4550
#define IMAGE_SCN_MEM_EXECUTE 0x20000000
struct SYSTEMTIME { WORD wYear,wMonth,wDayOfWeek,wDay,wHour,wMinute,wSecond,wMilliseconds; };
struct SYSTEM_INFO { DWORD dwAllocationGranularity; };
struct MEMORY_BASIC_INFORMATION { void* BaseAddress; void* AllocationBase; DWORD State; DWORD Protect; SIZE_T RegionSize; };
struct IMAGE_DOS_HEADER { WORD e_magic; LONG e_lfanew; };
struct IMAGE_FILE_HEADER { WORD NumberOfSections; };
struct IMAGE_NT_HEADERS { DWORD Signature; IMAGE_FILE_HEADER FileHeader; };
struct IMAGE_SECTION_HEADER { DWORD VirtualAddress; union { DWORD VirtualSize; } Misc; DWORD Characteristics; };
#define IMAGE_FIRST_SECTION(nt) ((const IMAGE_SECTION_HEADER*)((nt)+1))
inline void GetLocalTime(SYSTEMTIME* st){ std::memset(st,0,sizeof(*st)); }
template<size_t N, class... A> int sprintf_s(char (&b)[N], const char* f, A... a){ return std::snprintf(b,N,f,a...); }
inline int freopen_s(FILE**, const char*, const char*, FILE*){ return 0; }
inline BOOL AllocConsole(){ return 0; }
inline HWND GetConsoleWindow(){ return nullptr; }
inline HMENU GetSystemMenu(HWND, BOOL){ return nullptr; }
inline BOOL DeleteMenu(HMENU, unsigned, unsigned){ return 0; }
inline void OutputDebugStringA(const char*){}
inline int _stricmp(const char* a, const char* b){ return strcasecmp(a,b); }
inline DWORD GetLastError(){ return 0; }
inline HANDLE GetCurrentProcess(){ return nullptr; }
inline BOOL FlushInstructionCache(HANDLE, const void*, SIZE_T){ return 1; }
inline void GetSystemInfo(SYSTEM_INFO* s){ s->dwAllocationGranularity = 0x10000; }
inline SIZE_T VirtualQuery(const void* a, MEMORY_BASIC_INFORMATION* m, SIZE_T){ m->State = MEM_FREE; m->BaseAddress=(void*)a; return sizeof(*m); }
inline void* VirtualAlloc(void* a, SIZE_T n, DWORD, DWORD){ void* p = mmap(a, n, PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0); return p==MAP_FAILED?nullptr:p; }
inline BOOL VirtualProtect(void*, SIZE_T, DWORD, DWORD* o){ if(o)*o=0; return 1; }
inline HMODULE GetModuleHandleW(LPCWSTR){ return nullptr; }
inline BOOL GetModuleHandleExW(DWORD, LPCWSTR, HMODULE* h){ *h=nullptr; return 0; }
// Test hooks: game root and LOCALAPPDATA come from env vars.
inline DWORD CopyEnvW(const char* var, wchar_t* buf, DWORD n){ const char* v = std::getenv(var); if(!v) return 0; size_t l = std::mbstowcs(buf, v, n); if (l==(size_t)-1||l>=n) return 0; return (DWORD)l; }
inline DWORD GetModuleFileNameW(HMODULE h, wchar_t* buf, DWORD n){ if (h) return 0; return CopyEnvW("TEST_GAME_EXE", buf, n); }
inline DWORD GetModuleFileNameA(HMODULE, char*, DWORD){ return 0; }
inline DWORD GetEnvironmentVariableW(const wchar_t* name, wchar_t* buf, DWORD n){ return std::wcscmp(name, L"LOCALAPPDATA")==0 ? CopyEnvW("TEST_LOCALAPPDATA", buf, n) : 0; }
unsigned GetPrivateProfileIntA(const char* sec, const char* key, int def, const char* path);
DWORD GetPrivateProfileStringA(const char* sec, const char* key, const char* def, char* out, DWORD n, const char* path);
#define __declspec(x)
