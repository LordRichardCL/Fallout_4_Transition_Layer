#include "pch.h"
#include "detour.hpp"
#include "log.hpp"

#include <cstring>
#include <mutex>
#include <string>
#include <windows.h>

namespace Detour
{
    namespace
    {
        constexpr std::size_t kAbsJmpSize = 14;        // FF 25 00000000 <imm64>
        constexpr std::size_t kSlotSize = 128;         // relay + stub per hook
        constexpr std::size_t kPoolSize = 64 * 1024;
        constexpr std::int64_t kMaxRel32 = 0x7FFF0000; // keep a margin from INT32_MAX

        std::mutex g_poolMutex;
        std::uint8_t* g_pool = nullptr;
        std::size_t g_poolUsed = 0;

        void WriteAbsJmp(std::uint8_t* at, std::uintptr_t dest)
        {
            at[0] = 0xFF;
            at[1] = 0x25;
            std::memset(at + 2, 0, 4);
            std::memcpy(at + 6, &dest, sizeof(dest));
        }

        bool FitsRel32(std::int64_t v)
        {
            return v >= -kMaxRel32 && v <= kMaxRel32;
        }

        void* AllocNear(std::uintptr_t target, std::size_t size)
        {
            SYSTEM_INFO si{};
            GetSystemInfo(&si);
            const std::uintptr_t gran = si.dwAllocationGranularity;

            const std::uintptr_t lo = target > std::uintptr_t(kMaxRel32) ? target - kMaxRel32 : gran;
            const std::uintptr_t hi = target + kMaxRel32;

            auto tryAt = [&](std::uintptr_t addr) -> void* {
                MEMORY_BASIC_INFORMATION mbi{};
                if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)))
                    return nullptr;
                if (mbi.State != MEM_FREE)
                    return nullptr;
                return VirtualAlloc(reinterpret_cast<void*>(addr), size,
                    MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            };

            const std::uintptr_t start = target & ~(gran - 1);

            // Search downward first (below the image is usually free), then upward.
            for (std::uintptr_t a = start; a > lo && a >= gran; a -= gran) {
                if (void* p = tryAt(a))
                    return p;
            }
            for (std::uintptr_t a = start + gran; a < hi; a += gran) {
                if (void* p = tryAt(a))
                    return p;
            }
            return nullptr;
        }

        std::uint8_t* AllocSlot(std::uintptr_t target)
        {
            std::lock_guard<std::mutex> lock(g_poolMutex);

            auto reachable = [&](std::uint8_t* base) {
                const std::int64_t d = std::int64_t(reinterpret_cast<std::uintptr_t>(base)) - std::int64_t(target);
                return FitsRel32(d) && FitsRel32(d + std::int64_t(kPoolSize));
            };

            if (!g_pool || g_poolUsed + kSlotSize > kPoolSize || !reachable(g_pool)) {
                g_pool = static_cast<std::uint8_t*>(AllocNear(target, kPoolSize));
                g_poolUsed = 0;
                if (!g_pool)
                    return nullptr;
                std::memset(g_pool, 0xCC, kPoolSize);
            }

            std::uint8_t* slot = g_pool + g_poolUsed;
            g_poolUsed += kSlotSize;
            return slot;
        }

        std::string HexBytes(const std::uint8_t* p, std::size_t n)
        {
            static const char* digits = "0123456789ABCDEF";
            std::string s;
            for (std::size_t i = 0; i < n; ++i) {
                if (i) s.push_back(' ');
                s.push_back(digits[p[i] >> 4]);
                s.push_back(digits[p[i] & 0x0F]);
            }
            return s;
        }
    }

    std::uintptr_t ModuleBase()
    {
        return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    }

    bool IsInGameCode(std::uintptr_t addr, std::size_t len)
    {
        const std::uintptr_t base = ModuleBase();
        if (!base)
            return false;

        auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return false;
        auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return false;

        const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
            if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE))
                continue;
            const std::uintptr_t s = base + sec->VirtualAddress;
            const std::uintptr_t e = s + sec->Misc.VirtualSize;
            if (addr >= s && addr + len <= e)
                return true;
        }
        return false;
    }

    void* Install(std::uintptr_t target, const void* detour, const char* name)
    {
        if (!target || !detour) {
            logf("Detour[%s]: null target or detour.", name);
            return nullptr;
        }

        if (!IsInGameCode(target, 16)) {
            logf("Detour[%s]: target %p is not inside Fallout4.exe code - refusing to patch.",
                name, reinterpret_cast<void*>(target));
            return nullptr;
        }

        auto* src = reinterpret_cast<std::uint8_t*>(target);
        logf("Detour[%s]: target %p (RVA 0x%llX) bytes: %s",
            name, src,
            static_cast<unsigned long long>(target - ModuleBase()),
            HexBytes(src, 16).c_str());

        // Decode whole instructions covering at least 5 bytes.
        struct Piece { std::size_t offset; DecodedInsn insn; };
        Piece pieces[8];
        std::size_t pieceCount = 0;
        std::size_t copied = 0;
        bool terminal = false;

        while (copied < 5) {
            if (pieceCount == std::size(pieces)) {
                logf("Detour[%s]: prologue too fragmented.", name);
                return nullptr;
            }
            DecodedInsn insn;
            if (!DecodeInstruction(src + copied, 32, insn)) {
                logf("Detour[%s]: unsupported instruction at +%zu (%s) - not hooking. "
                     "Check that the RVA points at the start of the function.",
                    name, copied, HexBytes(src + copied, 8).c_str());
                return nullptr;
            }
            pieces[pieceCount++] = { copied, insn };
            copied += insn.length;
            if (insn.isTerminal) {
                terminal = true;
                break;
            }
        }

        if (copied < 5) {
            logf("Detour[%s]: function too short to hook (%zu bytes before an unconditional jump).", name, copied);
            return nullptr;
        }

        std::uint8_t* slot = AllocSlot(target);
        if (!slot) {
            logf("Detour[%s]: could not allocate trampoline memory near target.", name);
            return nullptr;
        }

        // Layout: [relay: abs jmp -> detour][pad][stub: relocated prologue + abs jmp back]
        std::uint8_t* relay = slot;
        std::uint8_t* stub = slot + 16;
        WriteAbsJmp(relay, reinterpret_cast<std::uintptr_t>(detour));

        std::size_t pos = 0;
        for (std::size_t k = 0; k < pieceCount; ++k) {
            const Piece& pc = pieces[k];
            const std::uint8_t* from = src + pc.offset;

            if (pc.insn.isJmpRel32) {
                std::int32_t rel = 0;
                std::memcpy(&rel, from + pc.insn.length - 4, 4);
                const std::uintptr_t dest = reinterpret_cast<std::uintptr_t>(from) + pc.insn.length + rel;
                WriteAbsJmp(stub + pos, dest);
                pos += kAbsJmpSize;
                continue;
            }

            std::memcpy(stub + pos, from, pc.insn.length);

            if (pc.insn.ripDispOffset >= 0) {
                std::int32_t disp = 0;
                std::memcpy(&disp, from + pc.insn.ripDispOffset, 4);
                const std::int64_t newDisp = std::int64_t(disp) +
                    (std::int64_t(reinterpret_cast<std::uintptr_t>(from)) -
                     std::int64_t(reinterpret_cast<std::uintptr_t>(stub + pos)));
                if (!FitsRel32(newDisp)) {
                    logf("Detour[%s]: RIP-relative operand out of range after relocation.", name);
                    return nullptr; // slot is leaked (harmless, 128 bytes)
                }
                const std::int32_t nd = static_cast<std::int32_t>(newDisp);
                std::memcpy(stub + pos + pc.insn.ripDispOffset, &nd, 4);
            }
            pos += pc.insn.length;
        }

        if (!terminal) {
            WriteAbsJmp(stub + pos, target + copied);
            pos += kAbsJmpSize;
        }

        if (16 + pos > kSlotSize) {
            logf("Detour[%s]: internal error - stub overflow.", name);
            return nullptr;
        }
        FlushInstructionCache(GetCurrentProcess(), slot, kSlotSize);

        // Patch the target: JMP rel32 -> relay, pad the rest with INT3.
        DWORD oldProtect = 0;
        if (!VirtualProtect(src, copied, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            logf("Detour[%s]: VirtualProtect failed (%lu).", name, GetLastError());
            return nullptr;
        }

        const std::int64_t rel = std::int64_t(reinterpret_cast<std::uintptr_t>(relay)) -
                                 std::int64_t(target + 5);
        const std::int32_t rel32 = static_cast<std::int32_t>(rel);

        std::uint8_t patch[32]; // copied <= 4 + 15
        patch[0] = 0xE9;
        std::memcpy(patch + 1, &rel32, 4);
        for (std::size_t k = 5; k < copied; ++k)
            patch[k] = 0xCC;
        std::memcpy(src, patch, copied);

        DWORD tmp = 0;
        VirtualProtect(src, copied, oldProtect, &tmp);
        FlushInstructionCache(GetCurrentProcess(), src, copied);

        logf("Detour[%s]: installed (%zu prologue bytes relocated).", name, copied);
        return stub;
    }
}
