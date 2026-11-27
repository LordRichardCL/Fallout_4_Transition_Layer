#pragma once

#include <cstdint>

#include "detour_decoder.hpp"

namespace Detour
{
    // Base address of Fallout4.exe.
    std::uintptr_t ModuleBase();

    // True if [addr, addr+len) lies in an executable section of Fallout4.exe.
    bool IsInGameCode(std::uintptr_t addr, std::size_t len);

    // Install a JMP detour at 'target' that redirects to 'detour'.
    //
    // Returns a pointer that calls the ORIGINAL function (relocated prologue +
    // jump back), or nullptr on failure. On failure nothing is patched.
    //
    // Differences from the old SimpleTrampoline:
    //   * writes JMP (E9), not CALL (E8) - a CALL at a function entry pushes a
    //     bogus return address and misaligns the stack for the hook;
    //   * copies whole instructions (>= 5 bytes) instead of exactly 5 bytes;
    //   * relocates RIP-relative operands and a leading JMP rel32;
    //   * allocates its stub memory within +/-2 GB of the target so rel32
    //     jumps are always encodable, and reaches the hook via an absolute
    //     jump (the DLL may be loaded further than 2 GB away);
    //   * validates the target is inside Fallout4.exe's code before patching.
    void* Install(std::uintptr_t target, const void* detour, const char* name);
}
