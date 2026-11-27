#pragma once

// ============================================================================
// Minimal x64 instruction-length decoder used by the detour engine.
//
// To detour a function we overwrite its first 5 bytes with a JMP. The
// instructions that occupied those bytes must be copied *whole* into a stub so
// the original function can still be called. The old SimpleTrampoline copied
// exactly 5 bytes, which splits instructions such as "sub rsp, 0x28"
// (48 83 EC 28) + "mov ..." and crashes the first time the original is called.
//
// This decoder understands the instructions that appear in MSVC function
// prologues. Anything it does not understand makes the hook installation fail
// cleanly instead of corrupting code. RIP-relative operands and a leading
// JMP rel32 (another mod's detour) are relocated.
// ============================================================================

#include <cstddef>
#include <cstdint>

namespace Detour
{
    struct DecodedInsn
    {
        std::size_t length = 0;
        int ripDispOffset = -1;       // offset of a RIP-relative disp32 inside the insn, or -1
        bool isJmpRel32 = false;      // E9 rel32 (relocated as an absolute jump)
        bool isTerminal = false;      // control never falls through (jmp)
    };

    inline bool DecodeInstruction(const std::uint8_t* p, std::size_t avail, DecodedInsn& out)
    {
        out = DecodedInsn{};
        std::size_t i = 0;
        bool opsize16 = false;
        bool rexW = false;

        // Legacy prefixes we accept (operand size, REP/REPNE used by SSE moves).
        while (i < avail && (p[i] == 0x66 || p[i] == 0xF2 || p[i] == 0xF3)) {
            if (p[i] == 0x66)
                opsize16 = true;
            ++i;
        }

        // REX
        if (i < avail && (p[i] & 0xF0) == 0x40) {
            rexW = (p[i] & 0x08) != 0;
            ++i;
        }

        if (i >= avail)
            return false;

        const std::uint8_t op = p[i++];
        const std::size_t immz = opsize16 ? 2 : 4;

        bool hasModRM = false;
        std::size_t imm = 0;
        int immByReg = -1;            // F6/F7: immediate only for /0 and /1
        bool rejectIndirectCall = false;

        if (op == 0x0F) {
            if (i >= avail)
                return false;
            const std::uint8_t op2 = p[i++];

            const bool known =
                (op2 >= 0x40 && op2 <= 0x4F) ||                 // cmovcc
                op2 == 0x10 || op2 == 0x11 ||                    // movups/movss/movsd
                op2 == 0x28 || op2 == 0x29 ||                    // movaps
                op2 == 0x2E || op2 == 0x2F ||                    // ucomiss/comiss
                op2 == 0x54 || op2 == 0x57 ||                    // andps/xorps
                op2 == 0x58 || op2 == 0x59 || op2 == 0x5C || op2 == 0x5E ||
                op2 == 0x6E || op2 == 0x6F || op2 == 0x7E || op2 == 0x7F ||
                op2 == 0xD6 || op2 == 0xEF ||
                op2 == 0xAF ||                                   // imul r, r/m
                op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF || // movzx/movsx
                op2 == 0x1F;                                     // multi-byte nop
            if (!known)
                return false;                                    // includes Jcc rel32 (0F 8x)
            hasModRM = true;
        }
        else if (op < 0x40) {
            const std::uint8_t low = op & 0x07;
            if (low <= 3)       hasModRM = true;                 // ALU r/m, r and r, r/m
            else if (low == 4)  imm = 1;                         // ALU al, imm8
            else if (low == 5)  imm = immz;                      // ALU eax, imm32
            else                return false;                    // segment prefixes / invalid in x64
        }
        else if (op >= 0x50 && op <= 0x5F) { /* push/pop reg */ }
        else if (op == 0x63) { hasModRM = true; }                // movsxd
        else if (op == 0x68) { imm = 4; }                        // push imm32
        else if (op == 0x69) { hasModRM = true; imm = immz; }
        else if (op == 0x6A) { imm = 1; }                        // push imm8
        else if (op == 0x6B) { hasModRM = true; imm = 1; }
        else if (op == 0x80 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6) { hasModRM = true; imm = 1; }
        else if (op == 0x81 || op == 0xC7) { hasModRM = true; imm = immz; }
        else if ((op >= 0x84 && op <= 0x8B) || op == 0x8D || op == 0x8F) { hasModRM = true; }
        else if (op >= 0x90 && op <= 0x99) { /* nop/xchg/cbw/cdq */ }
        else if (op == 0xA8) { imm = 1; }
        else if (op == 0xA9) { imm = immz; }
        else if (op >= 0xB0 && op <= 0xB7) { imm = 1; }
        else if (op >= 0xB8 && op <= 0xBF) { imm = rexW ? 8 : immz; }
        else if (op >= 0xD0 && op <= 0xD3) { hasModRM = true; }
        else if (op == 0xF6) { hasModRM = true; immByReg = 1; }
        else if (op == 0xF7) { hasModRM = true; immByReg = static_cast<int>(immz); }
        else if (op == 0xFE) { hasModRM = true; }
        else if (op == 0xFF) { hasModRM = true; rejectIndirectCall = true; }
        else if (op == 0xE9) {
            if (i + 4 > avail)
                return false;
            out.length = i + 4;
            out.isJmpRel32 = true;
            out.isTerminal = true;
            return true;
        }
        else {
            // E8 call, EB/7x short jumps, C3 ret, CC int3 padding, etc.
            return false;
        }

        if (hasModRM) {
            if (i >= avail)
                return false;
            const std::uint8_t modrm = p[i++];
            const std::uint8_t mod = modrm >> 6;
            const std::uint8_t reg = (modrm >> 3) & 0x07;
            const std::uint8_t rm = modrm & 0x07;

            if (rejectIndirectCall) {
                if (reg == 2 || reg == 3 || reg == 5 || reg == 7)
                    return false;                               // call / far jmp / invalid
                if (reg == 4)
                    out.isTerminal = true;                      // jmp r/m (e.g. another hook's FF 25)
            }

            if (immByReg >= 0)
                imm = (reg == 0 || reg == 1) ? static_cast<std::size_t>(immByReg) : 0;

            std::size_t disp = 0;
            if (mod != 3) {
                std::uint8_t sibBase = 0xFF;
                if (rm == 4) {
                    if (i >= avail)
                        return false;
                    sibBase = p[i++] & 0x07;
                }

                if (mod == 0) {
                    if (rm == 5) {
                        out.ripDispOffset = static_cast<int>(i);
                        disp = 4;
                    }
                    else if (rm == 4 && sibBase == 5) {
                        disp = 4;
                    }
                }
                else if (mod == 1) {
                    disp = 1;
                }
                else {
                    disp = 4;
                }
            }
            i += disp;
        }

        i += imm;
        if (i > avail || i > 15)
            return false;

        out.length = i;
        return true;
    }
}
