#include "pch.h"
#include "iat.hpp"

#include "log.hpp"
#include "utils.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <mutex>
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
    bool g_wrapped = false;

    // ---- Emergency file serving (immutable after install) -------------
    std::vector<std::pair<std::wstring, std::wstring>> g_plugins;   // lower file name -> target
    std::wstring g_pluginsTxt;
    std::string g_archiveSuffix;                                   // ", a.ba2, b.ba2"
    bool g_installed = false;

    std::atomic<std::uint32_t> g_pluginOpens{ 0 };
    std::atomic<std::uint32_t> g_pluginsTxtOpens{ 0 };
    std::atomic<std::uint32_t> g_archiveReads{ 0 };
    std::atomic<std::uint32_t> g_archiveTooLong{ 0 };

    // ---- Full archive list supply (Renewed Archive Loader technique) ---
    std::mutex g_listLock;
    std::string g_fullList;          // the list to supply (immutable after install)
    std::string g_received;          // what the game received from its INI read (last read)
    bool g_listInstalled = false;
    std::atomic<bool> g_listTriggered{ false };
    std::atomic<bool> g_listSupplied{ false };
    std::vector<std::pair<char**, char*>> g_listSlots;   // setting objects changed, with their original values
    std::string g_listResult = "not needed";

    // The game's INI read keeps 1,023 characters.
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

    // ------------------------------------------------------------------
    // Archive list supply
    // ------------------------------------------------------------------
    bool Readable(const void* p, std::size_t n)
    {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!p || VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT)
            return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
            return false;
        const auto at = reinterpret_cast<std::uintptr_t>(p);
        const auto end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        return at < end && n <= end - at;
    }

    // A pointer next to the value that names the setting: "sResourceArchiveList2"
    // (any case, with or without ":Archive").
    bool NameLike(const char* p)
    {
        static const char want[] = "sresourcearchivelist2";
        const std::size_t n = sizeof(want) - 1;
        if (!p || !Readable(p, n + 1))
            return false;
        for (std::size_t i = 0; i < n; ++i)
            if (std::tolower(static_cast<unsigned char>(p[i])) != want[i])
                return false;
        return p[n] == 0 || p[n] == ':';
    }

    // The game's setting objects whose value is the text it received: a
    // pointer (in the executable's writable data) to an exact copy of that
    // text, with a pointer to the setting's name within 24 bytes.
    std::vector<char**> FindSettingSlots(const std::string& received)
    {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> regions;
        {
            SYSTEM_INFO si;
            GetSystemInfo(&si);
            auto* at = static_cast<std::uint8_t*>(si.lpMinimumApplicationAddress);
            auto* end = static_cast<std::uint8_t*>(si.lpMaximumApplicationAddress);
            MEMORY_BASIC_INFORMATION mbi{};
            while (at < end && VirtualQuery(at, &mbi, sizeof(mbi)) == sizeof(mbi)) {
                auto* base = static_cast<std::uint8_t*>(mbi.BaseAddress);
                const DWORD prot = mbi.Protect & 0xFF;
                const bool readable = prot == PAGE_READONLY || prot == PAGE_READWRITE || prot == PAGE_EXECUTE_READ ||
                                      prot == PAGE_EXECUTE_READWRITE || prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_WRITECOPY;
                if (mbi.State == MEM_COMMIT && readable && !(mbi.Protect & PAGE_GUARD) &&
                    (mbi.Type == MEM_PRIVATE || mbi.Type == MEM_IMAGE))
                    regions.emplace_back(reinterpret_cast<std::uintptr_t>(base), reinterpret_cast<std::uintptr_t>(base) + mbi.RegionSize);
                at = base + mbi.RegionSize;
            }
        }
        auto inside = [&](std::uintptr_t v, std::size_t n) {
            auto it = std::upper_bound(regions.begin(), regions.end(), v,
                [](std::uintptr_t x, const std::pair<std::uintptr_t, std::uintptr_t>& r) { return x < r.first; });
            if (it == regions.begin())
                return false;
            --it;
            return v >= it->first && v < it->second && n <= it->second - v;
        };

        std::vector<char**> found;
        auto* image = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(image + reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
        auto* sections = IMAGE_FIRST_SECTION(nt);
        const std::size_t want = received.size() + 1;
        auto nameNear = [&](std::uintptr_t at) {
            for (int off : { 8, -8, 16, -16, 24, -24 }) {
                const auto p = at + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(off));
                if (inside(p, 8) && NameLike(*reinterpret_cast<const char* const*>(p)))
                    return true;
            }
            return false;
        };
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            const auto& sec = sections[i];
            if (!(sec.Characteristics & IMAGE_SCN_MEM_WRITE))
                continue;
            const auto secBegin = reinterpret_cast<std::uintptr_t>(image + sec.VirtualAddress);
            const auto secEnd = secBegin + std::min<std::size_t>(sec.Misc.VirtualSize, nt->OptionalHeader.SizeOfImage - sec.VirtualAddress);
            for (const auto& r : regions) {
                const auto from = std::max(r.first, secBegin), to = std::min(r.second, secEnd);
                for (auto at = (from + 7) & ~std::uintptr_t(7); at + 8 <= to; at += 8) {
                    const auto v = *reinterpret_cast<const std::uintptr_t*>(at);
                    if (v < 0x10000 || !inside(v, want))
                        continue;
                    const auto* text = reinterpret_cast<const char*>(v);
                    if (text == received.data() || std::memcmp(text, received.data(), received.size()) != 0 ||
                        text[received.size()] != 0)
                        continue;
                    if (nameNear(at))
                        found.push_back(reinterpret_cast<char**>(at));
                }
            }
        }
        if (found.size() > 4)   // not certain which one it is: change nothing
            found.clear();
        return found;
    }

    // Called when the game opens its first archive (every INI read is over).
    void SupplyArchiveList()
    {
        if (g_listTriggered.exchange(true))
            return;
        std::string received;
        {
            std::lock_guard<std::mutex> lock(g_listLock);
            received = g_received;
        }
        std::string result;
        if (received.size() < 32)
            result = "not supplied: the game's read of sResourceArchiveList2 was not seen";
        else if (g_fullList.compare(0, received.size(), received) != 0)
            result = "not supplied: what the game read is not the start of the list (Fallout4Custom.ini changed?)";
        else if (received.size() >= g_fullList.size())
            result = "not needed: the game read the whole list";
        else {
            std::vector<char**> slots = FindSettingSlots(received);
            if (slots.empty()) {
                result = "not supplied: the game's archive list setting could not be identified with certainty";
            }
            else {
                char* full = new char[g_fullList.size() + 1];   // stays allocated for the session
                std::memcpy(full, g_fullList.c_str(), g_fullList.size() + 1);
                for (char** slot : slots) {
                    g_listSlots.emplace_back(slot, *slot);
                    InterlockedExchangePointer(reinterpret_cast<PVOID*>(slot), full);
                }
                g_listSupplied = true;
                result = "supplied: " + std::to_string(g_fullList.size()) + " characters (the game read " +
                         std::to_string(received.size()) + ")";
            }
        }
        {
            std::lock_guard<std::mutex> lock(g_listLock);
            g_listResult = result;
        }
        logf("Archive list %s.", result.c_str());
    }

    bool IsArchive(const std::wstring& lower)
    {
        return EndsWith(lower, L".ba2");
    }

    // ------------------------------------------------------------------
    // Emergency file serving
    // ------------------------------------------------------------------
    const std::wstring* RedirectFor(const std::wstring& lowerPath, DWORD access, DWORD disposition)
    {
        if (!g_installed)
            return nullptr;
        std::wstring lower = lowerPath;
        for (auto& c : lower)
            if (c == L'/')
                c = L'\\';

        const std::size_t slash = lower.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            const std::wstring file = lower.substr(slash + 1);
            const std::size_t prev = slash == 0 ? std::wstring::npos : lower.find_last_of(L'\\', slash - 1);
            const std::size_t from = prev == std::wstring::npos ? 0 : prev + 1;
            if (lower.substr(from, slash - from) == L"data") {
                for (const auto& kv : g_plugins)
                    if (kv.first == file) {
                        g_pluginOpens.fetch_add(1, std::memory_order_relaxed);
                        return &kv.second;
                    }
            }
        }
        const DWORD writeBits = GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_ALL;
        if (!g_pluginsTxt.empty() && EndsWith(lower, L"\\fallout4\\plugins.txt") && !(access & writeBits) &&
            (disposition == OPEN_EXISTING || disposition == OPEN_ALWAYS)) {
            g_pluginsTxtOpens.fetch_add(1, std::memory_order_relaxed);
            return &g_pluginsTxt;
        }
        return nullptr;
    }

    const std::wstring* BeforeOpen(LPCWSTR name, DWORD access, DWORD disposition)
    {
        if (!name)
            return nullptr;
        const std::wstring lower = LowerW(name);
        if (g_listInstalled && !g_listTriggered && IsArchive(lower))
            SupplyArchiveList();
        return RedirectFor(lower, access, disposition);
    }

    HANDLE WINAPI OnCreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                                DWORD flags, HANDLE templ)
    {
        if (const std::wstring* target = BeforeOpen(name, access, disposition))
            return g_prevW(target->c_str(), access, share, sa, disposition, flags, templ);
        return g_prevW(name, access, share, sa, disposition, flags, templ);
    }

    HANDLE WINAPI OnCreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                                DWORD flags, HANDLE templ)
    {
        if (name) {
            wchar_t wide[MAX_PATH * 4];
            if (MultiByteToWideChar(CP_ACP, 0, name, -1, wide, static_cast<int>(std::size(wide))) > 0) {
                if (const std::wstring* target = BeforeOpen(wide, access, disposition))
                    return ::CreateFileW(target->c_str(), access, share, sa, disposition, flags, templ);
            }
        }
        return g_prevA(name, access, share, sa, disposition, flags, templ);
    }

    DWORD WINAPI OnGetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, LPSTR out, DWORD size, LPCSTR file)
    {
        DWORD len = g_prevIni(section, key, def, out, size, file);
        if (!section || !key || !out || size == 0 || _stricmp(section, "Archive") != 0 ||
            _stricmp(key, "sResourceArchiveList2") != 0)
            return len;

        // Emergency serving: append the compiled plugins' archives.
        if (g_installed && !g_archiveSuffix.empty()) {
            const char* suffix = g_archiveSuffix.c_str();
            std::size_t add = g_archiveSuffix.size();
            if (len == 0) {
                suffix += 2;
                add -= 2;
            }
            const std::size_t limit = std::min<std::size_t>(size - 1, kArchiveListLimit);
            if (len + add > limit) {
                g_archiveTooLong.fetch_add(1, std::memory_order_relaxed);
            }
            else {
                std::memcpy(out + len, suffix, add);
                out[len + add] = '\0';
                len = static_cast<DWORD>(len + add);
                g_archiveReads.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // Archive list supply: remember exactly what the game received.
        if (g_listInstalled) {
            std::lock_guard<std::mutex> lock(g_listLock);
            g_received.assign(out, len);
        }
        return len;
    }

    // Fallout4.exe's import slot for a kernel32 function.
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

    // Wrap the three imports once; returns a description of what is missing.
    std::string EnsureWrapped(bool& openOk, bool& iniOk)
    {
        static bool w = false, a = false, ini = false;
        if (!g_wrapped) {
            w = WrapImport("CreateFileW", &OnCreateFileW, g_prevW);
            a = WrapImport("CreateFileA", &OnCreateFileA, g_prevA);
            ini = WrapImport("GetPrivateProfileStringA", &OnGetPrivateProfileStringA, g_prevIni);
            g_wrapped = true;
            logf("Imports wrapped: CreateFileW %s, CreateFileA %s, GetPrivateProfileStringA %s.",
                w ? "yes" : "NO", a ? "yes" : "no", ini ? "yes" : "NO");
        }
        openOk = w;
        iniOk = ini;
        return {};
    }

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

    bool openOk = false, iniOk = false;
    EnsureWrapped(openOk, iniOk);
    if (!openOk) {
        error = "Fallout4.exe does not import CreateFileW from kernel32 - cannot serve compiled plugins";
        return false;
    }
    if (!iniOk && !config.archives.empty())
        error = "Fallout4.exe does not import GetPrivateProfileStringA - compiled plugins' archives will not load";

    g_installed = true;
    logf("FileRedirects: installed (%zu plugins, plugins.txt %s, %zu archives).",
        g_plugins.size(), g_pluginsTxt.empty() ? "not served" : "served", config.archives.size());
    return error.empty();
}

bool InstallArchiveListSupply(const std::string& fullList, std::string& error)
{
    if (fullList.size() <= kArchiveListLimit)
        return true;   // the game reads it whole by itself
    if (GetModuleHandleW(L"MultiplexerArchiveLoader.dll")) {
        std::lock_guard<std::mutex> lock(g_listLock);
        g_listResult = "left to MultiplexerArchiveLoader.dll (Multiplexer Renewed)";
        logf("Archive list: %zu characters - MultiplexerArchiveLoader.dll is loaded and supplies it.", fullList.size());
        return true;
    }
    g_fullList = fullList;
    bool openOk = false, iniOk = false;
    EnsureWrapped(openOk, iniOk);
    if (!openOk || !iniOk) {
        error = "Fallout4.exe's file / INI imports could not be wrapped - only the first 1,023 characters of "
                "the archive list load";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_listLock);
        g_listResult = "waiting for the game to open its first archive";
    }
    g_listInstalled = true;
    logf("Archive list: %zu characters (game keeps %zu) - the full list is supplied when archives load.",
        fullList.size(), kArchiveListLimit);
    return true;
}

void RestoreArchiveListSetting()
{
    for (const auto& kv : g_listSlots)
        InterlockedExchangePointer(reinterpret_cast<PVOID*>(kv.first), kv.second);
    if (!g_listSlots.empty())
        logf("Archive list: original setting value restored (every archive is open now).");
    g_listSlots.clear();
}

std::string ArchiveListSupplyStatus()
{
    std::lock_guard<std::mutex> lock(g_listLock);
    return g_listResult;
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

std::filesystem::path DocumentsFallout4Dir()
{
    return DocumentsFallout4();
}
