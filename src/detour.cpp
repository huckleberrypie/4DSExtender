#include "detour.h"
#include "log.h"

#include <string.h>

namespace m4w {
namespace {

struct Detour {
    void *target;
    void *trampoline;
    int length;
    unsigned char saved[24];
    Detour *next;
};

Detour *g_detours = NULL;

// ---- x86 instruction length ------------------------------------------------

// The operands of a ModRM byte: the byte itself, a SIB byte, and a
// displacement. p must point at the ModRM byte, not at the opcode.
int modrm_length(const unsigned char *p) {
    unsigned char modrm = p[0];
    int mod = modrm >> 6;
    int rm = modrm & 7;
    int length = 1;

    if (mod != 3 && rm == 4) {
        unsigned char sib = p[length];
        ++length;
        if (mod == 0 && (sib & 7) == 5)
            length += 4;
    }
    if (mod == 0 && rm == 5)
        length += 4;
    else if (mod == 1)
        length += 1;
    else if (mod == 2)
        length += 4;
    return length;
}

const int kRegField = 3;   // (modrm >> 3) & 7

// Enough of the 32-bit encoding for the prologue of a VC6 function. Returns 0
// on anything it is not sure of, which makes the caller refuse to hook instead
// of guessing. A relative branch is reported through `relative`: its copied
// bytes would jump to the wrong place in the trampoline.
int instruction_length(const unsigned char *p, bool *relative) {
    int i = 0;
    bool operand16 = false;

    for (;;) {
        unsigned char b = p[i];
        if (b == 0x66) { operand16 = true; ++i; continue; }
        if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E ||
            b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65) {
            ++i;
            continue;
        }
        break;
    }

    const unsigned char *q = p + i;   // the opcode
    unsigned char op = q[0];
    int imm = operand16 ? 2 : 4;

    if (op == 0x0F) {
        unsigned char op2 = q[1];
        if (op2 >= 0x80 && op2 <= 0x8F) {   // jcc rel32
            *relative = true;
            return i + 6;
        }
        if (op2 == 0x1F)                    // nop r/m, the multi-byte hint
            return i + 2 + modrm_length(q + 2);
        // The other two-byte opcodes take a ModRM too, but they are rare in a
        // prologue and a wrong guess would cut an instruction: refuse.
        return 0;
    }

    if (op == 0x9A || op == 0xEA)           // far call / far jmp
        return 0;

    // The r/m forms: the ALU group's direction bit, test/xchg/mov/lea/pop,
    // the shifts, the x87 escapes, and the group opcodes.
    if ((op <= 0x3B && (op & 0x07) <= kRegField) ||
        (op >= 0x84 && op <= 0x8F) ||
        (op >= 0xD0 && op <= 0xD3) || (op >= 0xD8 && op <= 0xDF) ||
        op == 0x62 || op == 0x63 || op == 0xC4 || op == 0xC5 ||
        op == 0xFE || op == 0xFF)
        return i + 1 + modrm_length(q + 1);

    if (op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1 ||
        op == 0xC6 || op == 0x6B)
        return i + 1 + modrm_length(q + 1) + 1;

    if (op == 0x81 || op == 0xC7 || op == 0x69)
        return i + 1 + modrm_length(q + 1) + imm;

    if (op == 0xF6)
        return i + 1 + modrm_length(q + 1) + (((q[1] >> kRegField) & 7) <= 1 ? 1 : 0);
    if (op == 0xF7)
        return i + 1 + modrm_length(q + 1) + (((q[1] >> kRegField) & 7) <= 1 ? imm : 0);

    if (op >= 0x40 && op <= 0x5F) return i + 1;      // inc/dec/push/pop reg
    if (op >= 0x70 && op <= 0x7F) { *relative = true; return i + 2; }
    if (op >= 0x90 && op <= 0x97) return i + 1;      // nop/xchg eax
    if (op >= 0x98 && op <= 0x9F) return i + 1;
    if (op >= 0xA0 && op <= 0xA3) return i + 5;      // mov al/eax, moffs
    if (op >= 0xA4 && op <= 0xA7) return i + 1;      // movs/cmps
    if (op >= 0xAA && op <= 0xAF) return i + 1;      // stos/lods/scas
    if (op >= 0xB0 && op <= 0xB7) return i + 2;      // mov r8, imm8
    if (op >= 0xB8 && op <= 0xBF) return i + 1 + imm; // mov r32, imm32
    if (op >= 0xE0 && op <= 0xE3) { *relative = true; return i + 2; }  // loop/jecxz
    if (op >= 0xE4 && op <= 0xE7) return i + 2;      // in/out, imm8
    if (op >= 0xEC && op <= 0xEF) return i + 1;      // in/out, dx

    switch (op) {
    case 0x04: case 0x0C: case 0x14: case 0x1C:
    case 0x24: case 0x2C: case 0x34: case 0x3C:
    case 0xA8: case 0xCD:
        return i + 2;
    case 0x05: case 0x0D: case 0x15: case 0x1D:
    case 0x25: case 0x2D: case 0x35: case 0x3D:
    case 0xA9: case 0x68:
        return i + 1 + imm;
    case 0x6A:
        return i + 2;
    case 0xE8: case 0xE9:                    // call/jmp rel32
        *relative = true;
        return i + 5;
    case 0xEB:                               // jmp rel8
        *relative = true;
        return i + 2;
    case 0x06: case 0x07: case 0x0E: case 0x16: case 0x17: case 0x1E: case 0x1F:
    case 0x27: case 0x2F: case 0x37: case 0x3F:
    case 0x60: case 0x61:
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:
    case 0x90:
    case 0x9B: case 0x9C: case 0x9D: case 0x9E: case 0x9F:
    case 0xC3: case 0xC9: case 0xCB: case 0xCC: case 0xCE: case 0xCF:
    case 0xD7: case 0xF1: case 0xF4: case 0xF5: case 0xF8: case 0xF9:
    case 0xFA: case 0xFB: case 0xFC: case 0xFD:
    case 0xA4: case 0xA5: case 0xA6: case 0xA7:
    case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
        return i + 1;
    case 0xC2: case 0xCA:
        return i + 3;
    case 0xC8:
        return i + 4;
    case 0xD4: case 0xD5:
        return i + 2;
    default:
        return 0;
    }
}

// ---- detour installation ---------------------------------------------------

void write_jump(unsigned char *at, const void *destination) {
    at[0] = 0xE9;
    long delta = (long)((const unsigned char *)destination - (at + 5));
    memcpy(at + 1, &delta, 4);
}

} // namespace

bool InstallDetour(void *target, void *replacement, void **original) {
    if (!target || !replacement || !original)
        return false;

    unsigned char *code = (unsigned char *)target;
    int length = 0;
    bool relative = false;
    while (length < 5) {
        int step = instruction_length(code + length, &relative);
        if (step <= 0 || step > 16) {
            Logf("detour: cannot decode prologue at %p (byte %02X)", target,
                 (unsigned)code[length]);
            return false;
        }
        length += step;
        if (length > 20) {
            Logf("detour: prologue at %p is too long for a jump", target);
            return false;
        }
    }
    if (relative) {
        // A copied relative branch would jump to the wrong place in the
        // trampoline. The detour does not relocate them.
        Logf("detour: %p: the prologue branches; refusing to hook", target);
        return false;
    }

    unsigned char *trampoline = (unsigned char *)VirtualAlloc(
        NULL, length + 8, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!trampoline) {
        Logf("detour: VirtualAlloc failed (%lu)", GetLastError());
        return false;
    }
    memcpy(trampoline, code, length);
    write_jump(trampoline + length, (const unsigned char *)target + length);

    Detour *record = (Detour *)malloc(sizeof(Detour));
    if (!record) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return false;
    }
    record->target = target;
    record->trampoline = trampoline;
    record->length = length;
    memcpy(record->saved, code, length);

    DWORD old = 0;
    if (!VirtualProtect(code, length, PAGE_EXECUTE_READWRITE, &old)) {
        Logf("detour: VirtualProtect failed at %p (%lu)", target, GetLastError());
        VirtualFree(trampoline, 0, MEM_RELEASE);
        free(record);
        return false;
    }
    write_jump(code, replacement);
    for (int i = 5; i < length; ++i)
        code[i] = 0x90;
    VirtualProtect(code, length, old, &old);
    FlushInstructionCache(GetCurrentProcess(), code, length);

    record->next = g_detours;
    g_detours = record;
    *original = trampoline;
    Logf("detour: %p -> %p (%d bytes)", target, replacement, length);
    return true;
}

void RemoveDetour(void *target) {
    Detour **link = &g_detours;
    while (*link) {
        Detour *record = *link;
        if (record->target == target) {
            DWORD old = 0;
            if (VirtualProtect(target, record->length, PAGE_EXECUTE_READWRITE, &old)) {
                memcpy(target, record->saved, record->length);
                VirtualProtect(target, record->length, old, &old);
                FlushInstructionCache(GetCurrentProcess(), target, record->length);
            }
            VirtualFree(record->trampoline, 0, MEM_RELEASE);
            *link = record->next;
            free(record);
            return;
        }
        link = &record->next;
    }
}

void RemoveAllDetours() {
    while (g_detours)
        RemoveDetour(g_detours->target);
}

} // namespace m4w
