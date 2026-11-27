#include "pch.h"
#include "iat.hpp"

#include "log.hpp"
#include "utils.hpp"

#include <atomic>
#include <cstring>
#include <windows.h>
#include <shlobj.h>

#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace fs = std::filesystem;

namespace
{
    using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    using CreateFileA_t = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    using GetPrivateProfileStringA_t = DWORD(WINAPI*)(LPCSTR, LPCSTR, LPCSTR, LPSTR, DWORD, LPCSTR);

    CreateFileW_t g_prevW = nullptr;
    CreateFileA_t g_prevA = nullptr;
    GetPrivateProfileStringA_t g_prevIni = nullptr;

    // Immutable after InstallFileRedirects (read from any thread).
    std::vector<std::pair<std::wstring, std::wstring>> g_plugins;   // lower file name -> target
    std::wstring g_pluginsTxt;
    std::string g_archiveSuffix;                                   // ", a.ba2, b.ba2"
    bool g_installed = false;

    std::atomic<std::uint32_t> g_pluginOpens{ 0 };
    std::atomic<std::uint32_t> g_pluginsTxtOpens{ 0 };
    std::atomic<std::uint32_t> g_archiveReads{ 0 };
    std::atomic<std::uint32_t> g_archiveTooLong{ 0 };

    // The game's INI read keeps 1,023 characters (Renewed archive loader).
    constexpr std::size_t kArchiveListLimit = 1023;

    wchar_t LowerW(wchar_t c) { return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c; }

    std::wstring LowerW(const std::wstring& s)
    {
        std::wstring o = s;
        for (auto& c : o)
            c = LowerW(c);
        return o;
    }

    bool EndsWith(const std::wstring& s, const wchar_t* suffix)
    {
        const std::size_t n = std::wcslen(suffix);
        return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
    }

    // Decide whether the game's open of 'path' must be served from elsewhere.
    const std::wstring* RedirectFor(LPCWSTR path, DWORD access, DWORD disposition)
    {
        if (!path || !g_installed)
            return nullptr;

        std::wstring lower = LowerW(path);
        for (auto& c : lower)
            if (c == L'/')
                c = L'\\';

        // ...\Data\<dummy>.esp (absolute or relative to the game folder)
        const std::size_t slash = lower.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            const std::wstring file = lower.substr(slash + 1);
            const std::size_t prev = lower.find_last_of(L'\\', slash - 1);
            const std::wstring parent = lower.substr(prev == std::wstring::npos ? 0 : prev + 1,
                slash - (prev == std::wstring::npos ? 0 : prev + 1));
            if (parent == L"data") {
                for (const auto& kv : g_plugins)
                    if (kv.first == file) {
                        g_pluginOpens.fetch_add(1, std::memory_order_relaxed);
                        return &kv.second;
                    }
            }
        }

        // ...\Fallout4\plugins.txt, read only
        const DWORD writeBits = GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_ALL;
        if (!g_pluginsTxt.empty() && EndsWith(lower, L"\\fallout4\\plugins.txt") && !(access & writeBits) &&
            (disposition == OPEN_EXISTING || disposition == OPEN_ALWAYS)) {
            g_pluginsTxtOpens.fetch_add(1, std::memory_order_relaxed);
            return &g_pluginsTxt;
        }
        return nullptr;
    }

    HANDLE WINAPI OnCreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                                DWORD flags, HANDLE templ)
    {
        if (const std::wstring* target = RedirectFor(name, access, disposition))
            return g_prevW(target->c_str(), access, share, sa, disposition, flags, templ);
        return g_prevW(name, access, share, sa, disposition, flags, templ);
    }

    HANDLE WINAPI OnCreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                                DWORD flags, HANDLE templ)
    {
        if (name) {
            wchar_t wide[MAX_PATH * 4];
            if (MultiByteToWideChar(CP_ACP, 0, name, -1, wide, static_cast<int>(std::size(wide))) > 0) {
                if (const std::wstring* target = RedirectFor(wide, access, disposition))
                    return ::CreateFileW(target->c_str(), access, share, sa, disposition, flags, templ);
            }
        }
        return g_prevA(name, access, share, sa, disposition, flags, templ);
    }

    DWORD WINAPI OnGetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, LPSTR out, DWORD size, LPCSTR file)
    {
        DWORD len = g_prevIni(section, key, def, out, size, file);
        if (!g_installed || g_archiveSuffix.empty() || !section || !key || !out || size == 0)
            return len;
        if (_stricmp(section, "Archive") != 0 || _stricmp(key, "sResourceArchiveList2") != 0)
            return len;

        const char* suffix = g_archiveSuffix.c_str();
        std::size_t add = g_archiveSuffix.size();
        if (len == 0) {   // empty list: no leading ", "
            suffix += 2;
            add -= 2;
        }
        const std::size_t limit = std::min<std::size_t>(size - 1, kArchiveListLimit);
        if (len + add > limit) {
            g_archiveTooLong.fetch_add(1, std::memory_order_relaxed);
            return len;
        }
        std::memcpy(out + len, suffix, add);
        out[len + add] = '\0';
        g_archiveReads.fetch_add(1, std::memory_order_relaxed);
        return static_cast<DWORD>(len + add);
    }

    // Fallout4.exe's import slot for a kernel32 function (same lookup as the
    // Renewed archive loader).
    void** ImportSlot(const char* function)
    {
        auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE)
            return nullptr;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress)
            return nullptr;
        for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
            if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), "kernel32.dll") != 0)
                continue;
            auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
            auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++slots) {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                    continue;
                auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(byName->Name), function) == 0)
                    return reinterpret_cast<void**>(&slots->u1.Function);
            }
        }
        return nullptr;
    }

    template <class F>
    bool WrapImport(const char* function, F wrapper, F& previous)
    {
        void** slot = ImportSlot(function);
        if (!slot)
            return false;
        DWORD old = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
            return false;
        previous = reinterpret_cast<F>(*slot);
        *slot = reinterpret_cast<void*>(wrapper);
        VirtualProtect(slot, sizeof(void*), old, &old);
        return true;
    }

    // FOLDERID_Documents, declared here so no uuid library is needed.
    const GUID kFolderDocuments = { 0xFDD39AD0, 0x238F, 0x46AF, { 0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7 } };

    fs::path DocumentsFallout4()
    {
        PWSTR docs = nullptr;
        fs::path out;
        if (SUCCEEDED(SHGetKnownFolderPath(kFolderDocuments, 0, nullptr, &docs)) && docs)
            out = fs::path(docs) / "My Games" / "Fallout4";
        CoTaskMemFree(docs);
        return out;
    }
}

bool InstallFileRedirects(const RedirectConfig& config, std::string& error)
{
    g_plugins.clear();
    for (const auto& kv : config.plugins)
        g_plugins.emplace_back(LowerW(fs::path(kv.first).wstring()), kv.second.wstring());
    g_pluginsTxt = config.pluginsTxt.wstring();
    g_archiveSuffix.clear();
    for (const auto& a : config.archives)
        g_archiveSuffix += ", " + a;

    const bool w = WrapImport("CreateFileW", &OnCreateFileW, g_prevW);
    const bool a = WrapImport("CreateFileA", &OnCreateFileA, g_prevA);
    const bool ini = config.archives.empty() || WrapImport("GetPrivateProfileStringA", &OnGetPrivateProfileStringA, g_prevIni);

    if (!w) {
        error = "Fallout4.exe does not import CreateFileW from kernel32 - cannot serve compiled plugins";
        return false;
    }
    if (!ini)
        error = "Fallout4.exe does not import GetPrivateProfileStringA - compiled plugins' archives will not load";
    if (!a)
        logf("FileRedirects: CreateFileA not imported (only CreateFileW is wrapped).");

    g_installed = true;
    logf("FileRedirects: installed (%zu plugins, plugins.txt %s, %zu archives).",
        g_plugins.size(), g_pluginsTxt.empty() ? "not served" : "served", config.archives.size());
    return ini;
}

RedirectStats GetRedirectStats()
{
    RedirectStats s;
    s.pluginOpens = g_pluginOpens.load();
    s.pluginsTxtOpens = g_pluginsTxtOpens.load();
    s.archiveListReads = g_archiveReads.load();
    s.archiveListTooLong = g_archiveTooLong.load();
    return s;
}

bool FileRedirectsInstalled()
{
    return g_installed;
}

std::string ArchiveListSuffix()
{
    return g_archiveSuffix;
}

std::size_t ArchiveListBudget()
{
    const fs::path dir = DocumentsFallout4();
    std::string value;
    bool found = false;
    for (const char* ini : { "Fallout4Custom.ini", "Fallout4.ini" }) {
        if (dir.empty())
            break;
        char buf[4096] = {};
        const std::string path = (dir / ini).string();
        DWORD n = GetPrivateProfileStringA("Archive", "sResourceArchiveList2", "\x01", buf, sizeof(buf), path.c_str());
        if (n == 1 && buf[0] == '\x01')
            continue;   // key not present in this file
        value.assign(buf, n);
        found = true;
        break;
    }
    if (!found)
        value = "Fallout4 - Animations.ba2";   // Fallout4_Default.ini (1.10.163)

    logf("Archive list: sResourceArchiveList2 is %zu characters (limit %zu).", value.size(), kArchiveListLimit);
    return value.size() >= kArchiveListLimit ? 0 : kArchiveListLimit - value.size();
}
