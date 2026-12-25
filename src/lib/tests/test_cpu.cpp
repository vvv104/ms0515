#include <doctest/doctest.h>

extern "C" {
#include <ms0515/core/board.h>
}

#include <ms0515/Emulator.hpp>
#include "EmulatorInternal.hpp"

/*
 * Helpers: write a small program into RAM at `base`, set PC there,
 * and step one instruction.  The Emulator wrapper provides readWord,
 * writeWord, stepInstruction, and direct cpu() access.
 */

TEST_SUITE("CPU") {

/* ── Helpers ─────────────────────────────────────────────────────────────── */

/*
 * Write an instruction sequence at `addr` and set PC there.
 * Returns the address past the last written word, for chaining.
 */
static uint16_t emit(ms0515::Emulator &emu, uint16_t addr,
                     std::initializer_list<uint16_t> words)
{
    for (uint16_t w : words) {
        emu.writeWord(addr, w);
        addr += 2;
    }
    return addr;
}

static void run_at(ms0515::Emulator &emu, uint16_t addr,
                   std::initializer_list<uint16_t> words)
{
    emit(emu, addr, words);
    ms0515::internal::cpu(emu).r[CPU_REG_PC] = addr;
    ms0515::internal::cpu(emu).halted = false;
    emu.stepInstruction();
}

static constexpr uint16_t BASE = 0x1000;

/* ── Initial state ───────────────────────────────────────────────────────── */

TEST_CASE("initial state after reset") {
    ms0515::Emulator emu;
    emu.reset();

    const auto &cpu = ms0515::internal::cpu(emu);
    CHECK(cpu.r[CPU_REG_PC] != 0);
    CHECK(cpu.halted == false);
    CHECK(cpu.waiting == false);
    /* Priority 7: the machine comes out of reset with interrupts
     * masked, as it does on the HALT restart.  The ROM's self-test
     * writes its pattern over the vector page and only lowers the
     * priority once the vectors are its own - at priority 0 a key
     * pressed during the test takes the keyboard interrupt through a
     * vector full of the pattern and the machine runs off. */
    CHECK(((cpu.psw >> 5) & 7) == 7);
}

/* ── MOV ─────────────────────────────────────────────────────────────────── */

TEST_CASE("MOV #imm, R0") {
    ms0515::Emulator emu;
    emu.reset();

    /* MOV #042, R0  →  012700, 000042 */
    run_at(emu, BASE, {012700, 000042});
    CHECK(ms0515::internal::cpu(emu).r[0] == 042);
}

TEST_CASE("MOV R0, R1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x1234;

    /* MOV R0, R1 → 010001 */
    run_at(emu, BASE, {010001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 0x1234);
}

TEST_CASE("MOV sets N flag for negative value") {
    ms0515::Emulator emu;
    emu.reset();

    /* MOV #0x8000, R0 */
    run_at(emu, BASE, {012700, 0x8000});
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) == 0);
}

TEST_CASE("MOV sets Z flag for zero") {
    ms0515::Emulator emu;
    emu.reset();

    /* MOV #0, R0 */
    run_at(emu, BASE, {012700, 0});
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) == 0);
}

/* ── MOVB ────────────────────────────────────────────────────────────────── */

TEST_CASE("MOVB sign-extends when dst is register") {
    ms0515::Emulator emu;
    emu.reset();

    /* MOVB #0xFF, R0 → 112700, 0x00FF */
    run_at(emu, BASE, {0112700, 0x00FF});
    /* MOVB to register sign-extends: 0xFF → 0xFFFF */
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xFFFF);
}

/* ── CLR ─────────────────────────────────────────────────────────────────── */

TEST_CASE("CLR R0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0xBEEF;

    /* CLR R0 → 005000 */
    run_at(emu, BASE, {005000});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_V) == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) == 0);
}

/* ── COM (one's complement) ──────────────────────────────────────────────── */

TEST_CASE("COM R0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x00FF;

    /* COM R0 → 005100 */
    run_at(emu, BASE, {005100});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xFF00);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) != 0);  /* C always set */
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_V) == 0);  /* V always cleared */
}

/* ── INC / DEC ───────────────────────────────────────────────────────────── */

TEST_CASE("INC R0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 5;

    /* INC R0 → 005200 */
    run_at(emu, BASE, {005200});
    CHECK(ms0515::internal::cpu(emu).r[0] == 6);
}

TEST_CASE("INC overflow sets V") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x7FFF;

    run_at(emu, BASE, {005200});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x8000);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_V) != 0);
}

TEST_CASE("DEC R0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 5;

    /* DEC R0 → 005300 */
    run_at(emu, BASE, {005300});
    CHECK(ms0515::internal::cpu(emu).r[0] == 4);
}

TEST_CASE("DEC zero wraps and sets N") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0;

    run_at(emu, BASE, {005300});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xFFFF);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) != 0);
}

/* ── NEG (negate) ────────────────────────────────────────────────────────── */

TEST_CASE("NEG R0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 1;

    /* NEG R0 → 005400 */
    run_at(emu, BASE, {005400});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xFFFF);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) != 0);  /* C set when result != 0 */
}

TEST_CASE("NEG zero clears C") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0;

    run_at(emu, BASE, {005400});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) == 0);
}

/* ── TST ─────────────────────────────────────────────────────────────────── */

TEST_CASE("TST R0 sets flags without modifying") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x8000;

    /* TST R0 → 005700 */
    run_at(emu, BASE, {005700});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x8000);  /* unchanged */
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_V) == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) == 0);
}

/* ── ADD / SUB ───────────────────────────────────────────────────────────── */

TEST_CASE("ADD R0, R1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 100;
    ms0515::internal::cpu(emu).r[1] = 200;

    /* ADD R0, R1 → 060001 */
    run_at(emu, BASE, {060001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 300);
}

TEST_CASE("ADD overflow sets V and C") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x8000;
    ms0515::internal::cpu(emu).r[1] = 0x8000;

    run_at(emu, BASE, {060001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_V) != 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) != 0);
}

TEST_CASE("SUB R0, R1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 50;
    ms0515::internal::cpu(emu).r[1] = 200;

    /* SUB R0, R1 → 160001 */
    run_at(emu, BASE, {0160001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 150);
}

/* ── CMP ─────────────────────────────────────────────────────────────────── */

TEST_CASE("CMP equal values sets Z") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 42;
    ms0515::internal::cpu(emu).r[1] = 42;

    /* CMP R0, R1 → 020001 */
    run_at(emu, BASE, {020001});
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) != 0);
    /* Operands unchanged */
    CHECK(ms0515::internal::cpu(emu).r[0] == 42);
    CHECK(ms0515::internal::cpu(emu).r[1] == 42);
}

TEST_CASE("CMP src > dst clears Z, clears N (unsigned)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 100;
    ms0515::internal::cpu(emu).r[1] = 50;

    run_at(emu, BASE, {020001});
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) == 0);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_N) == 0);
}

/* ── BIT / BIC / BIS ────────────────────────────────────────────────────── */

TEST_CASE("BIT R0, R1 tests bits without modifying") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x00F0;
    ms0515::internal::cpu(emu).r[1] = 0x0030;

    /* BIT R0, R1 → 030001 */
    run_at(emu, BASE, {030001});
    /* 0x00F0 & 0x0030 = 0x0030, non-zero → Z clear */
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_Z) == 0);
    CHECK(ms0515::internal::cpu(emu).r[1] == 0x0030);  /* unchanged */
}

TEST_CASE("BIC R0, R1 clears bits") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x00FF;
    ms0515::internal::cpu(emu).r[1] = 0x1234;

    /* BIC R0, R1 → 040001 */
    run_at(emu, BASE, {040001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 0x1200);
}

TEST_CASE("BIS R0, R1 sets bits") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x00FF;
    ms0515::internal::cpu(emu).r[1] = 0x1200;

    /* BIS R0, R1 → 050001 */
    run_at(emu, BASE, {050001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 0x12FF);
}

/* ── XOR ─────────────────────────────────────────────────────────────────── */

TEST_CASE("XOR R0, R1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0xFF00;
    ms0515::internal::cpu(emu).r[1] = 0x0FF0;

    /* XOR R0, R1 → 074001 */
    run_at(emu, BASE, {074001});
    CHECK(ms0515::internal::cpu(emu).r[1] == 0xF0F0);
}

/* ── ASR / ASL / ROR / ROL ───────────────────────────────────────────────── */

TEST_CASE("ASR R0 (arithmetic shift right)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x8004;

    /* ASR R0 → 006200 */
    run_at(emu, BASE, {006200});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xC002);  /* sign bit preserved */
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) == 0);  /* bit 0 was 0 */
}

TEST_CASE("ASL R0 (arithmetic shift left)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x4001;

    /* ASL R0 → 006300 */
    run_at(emu, BASE, {006300});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x8002);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) == 0);  /* bit 15 was 0 */
}

TEST_CASE("ROR R0 (rotate right through carry)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x0001;
    ms0515::internal::cpu(emu).psw &= ~CPU_PSW_C;  /* C = 0 */

    /* ROR R0 → 006000 */
    run_at(emu, BASE, {006000});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x0000);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) != 0);  /* old bit 0 → C */
}

TEST_CASE("ROL R0 (rotate left through carry)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x8000;
    ms0515::internal::cpu(emu).psw &= ~CPU_PSW_C;  /* C = 0 */

    /* ROL R0 → 006100 */
    run_at(emu, BASE, {006100});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x0000);
    CHECK((ms0515::internal::cpu(emu).psw & CPU_PSW_C) != 0);  /* old bit 15 → C */
}

/* ── ADC / SBC ───────────────────────────────────────────────────────────── */

TEST_CASE("ADC R0 adds carry") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 10;
    ms0515::internal::cpu(emu).psw |= CPU_PSW_C;

    /* ADC R0 → 005500 */
    run_at(emu, BASE, {005500});
    CHECK(ms0515::internal::cpu(emu).r[0] == 11);
}

TEST_CASE("SBC R0 subtracts carry") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 10;
    ms0515::internal::cpu(emu).psw |= CPU_PSW_C;

    /* SBC R0 → 005600 */
    run_at(emu, BASE, {005600});
    CHECK(ms0515::internal::cpu(emu).r[0] == 9);
}

/* ── SXT (sign extend) ──────────────────────────────────────────────────── */

TEST_CASE("SXT R0 when N=0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0xBEEF;
    ms0515::internal::cpu(emu).psw &= ~CPU_PSW_N;

    /* SXT R0 → 006700 */
    run_at(emu, BASE, {006700});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0);
}

TEST_CASE("SXT R0 when N=1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0;
    ms0515::internal::cpu(emu).psw |= CPU_PSW_N;

    run_at(emu, BASE, {006700});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xFFFF);
}

/* ── SWAB ────────────────────────────────────────────────────────────────── */

TEST_CASE("SWAB R0 swaps bytes") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x1234;

    /* SWAB R0 → 000300 */
    run_at(emu, BASE, {000300});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x3412);
}

/* ── Branch instructions ─────────────────────────────────────────────────── */

TEST_CASE("BR always branches") {
    ms0515::Emulator emu;
    emu.reset();

    /* BR +4 → 000402  (offset 2 words forward from PC after fetch) */
    run_at(emu, BASE, {000402});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

TEST_CASE("BR negative offset branches backward") {
    ms0515::Emulator emu;
    emu.reset();

    /* BR -2 → offset = -2, encoded as 0xFF (-1 in signed byte * 2)
     * Actually: offset byte = 0xFF → sign-extend to -1, * 2 = -2
     * PC after fetch = BASE+2, so target = BASE+2 + (-2) = BASE */
    run_at(emu, BASE, {static_cast<uint16_t>(000400 | 0xFF)});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE);
}

TEST_CASE("BNE branches when Z=0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw &= ~CPU_PSW_Z;

    /* BNE +4 → 001002 */
    run_at(emu, BASE, {001002});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

TEST_CASE("BNE does not branch when Z=1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw |= CPU_PSW_Z;

    run_at(emu, BASE, {001002});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2);
}

TEST_CASE("BEQ branches when Z=1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw |= CPU_PSW_Z;

    /* BEQ +4 → 001402 */
    run_at(emu, BASE, {001402});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

TEST_CASE("BPL branches when N=0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw &= ~CPU_PSW_N;

    /* BPL +4 → 100002 */
    run_at(emu, BASE, {0100002});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

TEST_CASE("BMI branches when N=1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw |= CPU_PSW_N;

    /* BMI +4 → 100402 */
    run_at(emu, BASE, {0100402});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

TEST_CASE("BHI branches when C=0 and Z=0") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw &= ~(CPU_PSW_C | CPU_PSW_Z);

    /* BHI +4 → 101002 */
    run_at(emu, BASE, {0101002});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

TEST_CASE("BLOS branches when C=1 or Z=1") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw |= CPU_PSW_C;

    /* BLOS +4 → 101402 */
    run_at(emu, BASE, {0101402});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 + 4);
}

/* ── SOB (subtract one and branch) ──────────────────────────────────────── */

TEST_CASE("SOB decrements and branches when non-zero") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 3;

    /* SOB R0, 2 → 077002 (reg=0, offset=2) */
    run_at(emu, BASE, {077002});
    CHECK(ms0515::internal::cpu(emu).r[0] == 2);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2 - 4);  /* offset*2 backward */
}

TEST_CASE("SOB does not branch when result is zero") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 1;

    run_at(emu, BASE, {077002});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2);  /* fall through */
}

/* ── JMP ─────────────────────────────────────────────────────────────────── */

TEST_CASE("JMP (R1)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[1] = 0x2000;

    /* JMP (R1) → 000111  (opcode 0001, mode=1, reg=1 → DD=011) */
    run_at(emu, BASE, {000111});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == 0x2000);
}

/* ── JSR / RTS ───────────────────────────────────────────────────────────── */

TEST_CASE("JSR PC,(R1) and RTS PC") {
    ms0515::Emulator emu;
    emu.reset();

    uint16_t subroutine = 0x2000;
    ms0515::internal::cpu(emu).r[1] = subroutine;
    ms0515::internal::cpu(emu).r[CPU_REG_SP] = 0x0800;

    /* JSR PC, (R1) → 004711 */
    run_at(emu, BASE, {004711});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == subroutine);

    /* Return address should be on stack */
    uint16_t ret_addr = emu.readWord(ms0515::internal::cpu(emu).r[CPU_REG_SP]);
    CHECK(ret_addr == BASE + 2);

    /* RTS PC → 000207 */
    run_at(emu, subroutine, {000207});
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2);
}

/* ── HALT / WAIT ─────────────────────────────────────────────────────────── */

TEST_CASE("HALT traps to restart vector 0172004") {
    /* On K1807VM1 the HALT instruction is a trap, not a stop:
     * pushes PC + PSW, sets PC = 0172004, PSW = 0340.  Mirrors the
     * behaviour of an external HALT signal handled in cpu.c. */
    ms0515::Emulator emu;
    emu.reset();
    /* Map full RAM through the dispatcher so the stack push lands in
     * writable memory.  Then point SP into the same window. */
    emu.writeWord(0177400, 0x007F);
    ms0515::internal::cpu(emu).r[CPU_REG_SP] = 0x4000;
    ms0515::internal::cpu(emu).psw = 0;                  /* known PSW for the push */
    uint16_t old_sp = ms0515::internal::cpu(emu).r[CPU_REG_SP];

    run_at(emu, BASE, {000000});

    CHECK(ms0515::internal::cpu(emu).halted == false);   /* not stopped */
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == 0172004);
    CHECK(ms0515::internal::cpu(emu).psw == 0340);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_SP] == (uint16_t)(old_sp - 4));  /* PC + PSW */
    /* Pushed PC is the address AFTER the HALT word — would be the
     * return point if a handler at 0172004 RTI'd back. */
    CHECK(emu.readWord(ms0515::internal::cpu(emu).r[CPU_REG_SP]) == BASE + 2);
    CHECK(emu.readWord(ms0515::internal::cpu(emu).r[CPU_REG_SP] + 2) == 0);  /* old PSW */
}

TEST_CASE("WAIT sets waiting flag") {
    ms0515::Emulator emu;
    emu.reset();

    /* WAIT → 000001 */
    run_at(emu, BASE, {000001});
    CHECK(ms0515::internal::cpu(emu).waiting == true);
}

/* ── NOP ─────────────────────────────────────────────────────────────────── */

TEST_CASE("NOP does nothing") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x1234;
    uint16_t old_psw = ms0515::internal::cpu(emu).psw;

    /* NOP → 000240 */
    run_at(emu, BASE, {000240});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x1234);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 2);
    CHECK(ms0515::internal::cpu(emu).psw == old_psw);
}

/* ── CCC / SCC (condition code control) ──────────────────────────────────── */

TEST_CASE("SCC sets all condition codes") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw &= ~0x0F;

    /* SCC (set all) → 000277 */
    run_at(emu, BASE, {000277});
    CHECK((ms0515::internal::cpu(emu).psw & 0x0F) == 0x0F);
}

TEST_CASE("CCC clears all condition codes") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw |= 0x0F;

    /* CCC (clear all) → 000257 */
    run_at(emu, BASE, {000257});
    CHECK((ms0515::internal::cpu(emu).psw & 0x0F) == 0);
}

/* ── Addressing modes ────────────────────────────────────────────────────── */

TEST_CASE("autoincrement mode: MOV (R1)+, R0") {
    ms0515::Emulator emu;
    emu.reset();

    uint16_t data_addr = 0x2000;
    emu.writeWord(data_addr, 0x5678);
    ms0515::internal::cpu(emu).r[1] = data_addr;

    /* MOV (R1)+, R0 → 012100 */
    run_at(emu, BASE, {012100});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x5678);
    CHECK(ms0515::internal::cpu(emu).r[1] == data_addr + 2);
}

TEST_CASE("autodecrement mode: MOV -(R1), R0") {
    ms0515::Emulator emu;
    emu.reset();

    uint16_t data_addr = 0x2000;
    emu.writeWord(data_addr, 0xABCD);
    ms0515::internal::cpu(emu).r[1] = data_addr + 2;

    /* MOV -(R1), R0 → 014100 */
    run_at(emu, BASE, {014100});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0xABCD);
    CHECK(ms0515::internal::cpu(emu).r[1] == data_addr);
}

TEST_CASE("register deferred mode: MOV (R1), R0") {
    ms0515::Emulator emu;
    emu.reset();

    uint16_t data_addr = 0x2000;
    emu.writeWord(data_addr, 0x9999);
    ms0515::internal::cpu(emu).r[1] = data_addr;

    /* MOV (R1), R0 → 011100 */
    run_at(emu, BASE, {011100});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x9999);
    CHECK(ms0515::internal::cpu(emu).r[1] == data_addr);  /* unchanged */
}

TEST_CASE("immediate mode uses PC autoincrement: MOV #val, R0") {
    ms0515::Emulator emu;
    emu.reset();

    /* MOV #0x1234, R0 → 012700, 0x1234
     * mode 2 reg 7 = (PC)+ = immediate */
    run_at(emu, BASE, {012700, 0x1234});
    CHECK(ms0515::internal::cpu(emu).r[0] == 0x1234);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == BASE + 4);
}

/* ── Memory write via addressing mode ────────────────────────────────────── */

TEST_CASE("MOV R0, (R1) writes to memory") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0x4242;

    uint16_t data_addr = 0x2000;
    ms0515::internal::cpu(emu).r[1] = data_addr;

    /* MOV R0, (R1) → 010011 */
    run_at(emu, BASE, {010011});
    CHECK(emu.readWord(data_addr) == 0x4242);
}

/* ── Trap instructions ───────────────────────────────────────────────────── */

TEST_CASE("EMT sets irq_emt flag") {
    ms0515::Emulator emu;
    emu.reset();

    /* EMT 0 → 104000 */
    run_at(emu, BASE, {0104000});
    CHECK(ms0515::internal::cpu(emu).irq_emt == true);
}

TEST_CASE("TRAP sets irq_trap flag") {
    ms0515::Emulator emu;
    emu.reset();

    /* TRAP 0 → 104400 */
    run_at(emu, BASE, {0104400});
    CHECK(ms0515::internal::cpu(emu).irq_trap == true);
}

TEST_CASE("BPT sets irq_bpt flag") {
    ms0515::Emulator emu;
    emu.reset();

    /* BPT → 000003 */
    run_at(emu, BASE, {000003});
    CHECK(ms0515::internal::cpu(emu).irq_bpt == true);
}

TEST_CASE("IOT sets irq_iot flag") {
    ms0515::Emulator emu;
    emu.reset();

    /* IOT → 000004 */
    run_at(emu, BASE, {000004});
    CHECK(ms0515::internal::cpu(emu).irq_iot == true);
}

/* ── Cycle-count audit (K1807VM1 spec via MAME T11) ─────────────────────── */

/* Run one MOV instruction with the given (src_mode/reg, dst_mode/reg)
 * and return the cycle count cpu_step reported.  Sets up RAM mapping
 * and points R0/R1 inside RAM so deferred/indexed modes don't touch
 * I/O registers.  PC-relative modes (reg=7) get a zero index/imm
 * word written after the instruction. */
static int mov_cycles_full(int sm, int sr, int dm, int dr)
{
    ms0515::Emulator emu;
    emu.reset();
    emu.writeWord(0177400, 0x007F);          /* full RAM mapping */
    ms0515::internal::cpu(emu).r[CPU_REG_SP] = 0x4000;

    uint16_t instr = 010000u                 /* MOV opcode */
                   | (uint16_t)(sm << 9)
                   | (uint16_t)(sr << 6)
                   | (uint16_t)(dm << 3)
                   | (uint16_t) dr;
    emu.writeWord(BASE,     instr);
    emu.writeWord(BASE + 2, 0);
    emu.writeWord(BASE + 4, 0);
    ms0515::internal::cpu(emu).r[CPU_REG_PC] = BASE;
    ms0515::internal::cpu(emu).halted = false;
    /* Point R0/R1 (and R2-R5 for safety) at writable RAM. */
    for (int i = 0; i < 6; ++i)
        ms0515::internal::cpu(emu).r[i] = (uint16_t)(0x3000 + i * 0x10);
    emu.stepInstruction();
    return ms0515::internal::cpu(emu).cycles;
}

static int mov_cycles(int sm, int dm)
{
    return mov_cycles_full(sm, 0, dm, 1);
}

TEST_CASE("MOV cycle counts match K1807VM1 spec (MAME T11 reference)") {
    /* Per src/devices/cpu/t11/t11ops.hxx: the MOV cost is the sum of
     * the source-operand cost plus the destination-operand
     * additional cost.  Source costs by mode:
     *   mode 0..7 = 9, 15, 15, 21, 18, 24, 24, 30
     * Destination additional costs by mode:
     *   mode 0..7 = 3, 12, 12, 18, 15, 21, 21, 27
     * MOV reg→reg = 9 + 3 = 12; MOV @R,@R = 15 + 12 = 27; etc. */
    constexpr int kSrcCost[8] = { 9, 15, 15, 21, 18, 24, 24, 30 };
    constexpr int kDstAdd[8]  = { 3, 12, 12, 18, 15, 21, 21, 27 };

    /* Spot-check the four corners of the matrix. */
    CHECK(mov_cycles(0, 0) == kSrcCost[0] + kDstAdd[0]);  /* 12 */
    CHECK(mov_cycles(1, 1) == kSrcCost[1] + kDstAdd[1]);  /* 27 */
    CHECK(mov_cycles(6, 6) == kSrcCost[6] + kDstAdd[6]);  /* 45 */
    CHECK(mov_cycles(7, 7) == kSrcCost[7] + kDstAdd[7]);  /* 57 */
}

TEST_CASE("MFPT writes K1807VM1 type code (4) to R0") {
    /* MFPT (000007) returns the CPU type identifier in R0.  The
     * K1807VM1 returns 4, matching the DEC T-11 / KDF-11 family.*/
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = 0xFFFF;                /* poison so we see the write */
    run_at(emu, BASE, {000007});
    CHECK(ms0515::internal::cpu(emu).r[0] == 4);
    CHECK(ms0515::internal::cpu(emu).irq_reserved == false); /* no trap */
}

/* ── Interrupt request API ───────────────────────────────────────────────── */

TEST_CASE("cpu_interrupt / cpu_clear_interrupt") {
    ms0515::Emulator emu;
    emu.reset();

    auto &cpu = ms0515::internal::cpu(emu);

    cpu_interrupt(&cpu, 3, CPU_VEC_KEYBOARD);
    CHECK(cpu.irq_virq[3] == true);
    CHECK(cpu.irq_virq_vec[3] == CPU_VEC_KEYBOARD);

    cpu_clear_interrupt(&cpu, 3);
    CHECK(cpu.irq_virq[3] == false);
}

/* ── Multi-instruction sequence ──────────────────────────────────────────── */

TEST_CASE("small loop: sum 1..5 using SOB") {
    ms0515::Emulator emu;
    emu.reset();

    /*
     * R0 = 5 (counter), R1 = 0 (accumulator)
     *
     * loop:  ADD R0, R1    ; 060001
     *        SOB R0, loop  ; 077002 (offset=2 words back)
     *
     * After SOB drops through (R0 hits 0) we land at the next address.
     * No HALT — that opcode now traps to the restart vector instead of
     * stopping the CPU, so the test runs an exact known number of
     * instructions (2 setup + 5 × 2 loop body) and inspects R1. */
    uint16_t addr = BASE;
    addr = emit(emu, addr, {012700, 5});       /* MOV #5, R0 */
    addr = emit(emu, addr, {012701, 0});       /* MOV #0, R1 */
    uint16_t loop = addr;
    addr = emit(emu, addr, {060001});          /* ADD R0, R1 */
    addr = emit(emu, addr, {077002});          /* SOB R0, loop (offset=2 words back) */
    (void)loop;

    ms0515::internal::cpu(emu).r[CPU_REG_PC] = BASE;
    ms0515::internal::cpu(emu).halted = false;

    /* 2 setup MOVs + 5 iterations × (ADD + SOB) = 12 instructions. */
    for (int i = 0; i < 12; i++)
        emu.stepInstruction();

    CHECK(ms0515::internal::cpu(emu).r[1] == 15);  /* 5+4+3+2+1 = 15 */
}

/* ── Register setters (public API) ───────────────────────────────────────── */

TEST_CASE("setPc and setSp move the registers and execution follows") {
    ms0515::Emulator emu;
    emu.reset();

    emu.setSp(0x0F00);
    CHECK(emu.sp() == 0x0F00);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_SP] == 0x0F00);

    emit(emu, BASE, {012700, 042});            /* MOV #042, R0 */
    emu.setPc(BASE);
    CHECK(emu.pc() == BASE);

    emu.stepInstruction();
    CHECK(ms0515::internal::cpu(emu).r[0] == 042);
    CHECK(emu.pc() == BASE + 4);
    CHECK(emu.sp() == 0x0F00);
}

/* ── Execution hook (public API) ─────────────────────────────────────────── */

static int      g_hookCalls = 0;
static uint16_t g_hookR0    = 0;

static void countingHook(ms0515_cpu *cpu)
{
    ++g_hookCalls;
    g_hookR0 = cpu->r[0];
}

TEST_CASE("setExecHook sees the instruction at its address about to run") {
    ms0515::Emulator emu;
    emu.reset();
    g_hookCalls = 0;

    emit(emu, BASE, {012700, 0101,              /* MOV #101, R0 */
                     0005200,                   /* INC R0       */
                     0000240});                 /* NOP          */
    emu.setPc(BASE);
    emu.setExecHook(BASE + 4, &countingHook);

    emu.stepInstruction();
    CHECK(g_hookCalls == 0);
    emu.stepInstruction();
    CHECK(g_hookCalls == 1);
    CHECK(g_hookR0 == 0101);                    /* before the INC */
    CHECK(ms0515::internal::cpu(emu).r[0] == 0102);

    emu.setExecHook(0, nullptr);
    emu.setPc(BASE + 4);
    emu.stepInstruction();
    CHECK(g_hookCalls == 1);
}

/* ── Where the T-11's own documents decide ──────────────────────────────── */

/* A stack at SP_AT holding the PC and the PS an RTI or RTT pops. */
static void stack_frame(ms0515::Emulator &emu, uint16_t pc, uint16_t ps)
{
    constexpr uint16_t SP_AT = 0x2000;
    emu.writeWord(SP_AT, pc);
    emu.writeWord(SP_AT + 2, ps);
    ms0515::internal::cpu(emu).r[CPU_REG_SP] = SP_AT;
}

TEST_CASE("RTI that sets T traps at once (UG 6.3.5.8)") {
    ms0515::Emulator emu;
    emu.reset();
    stack_frame(emu, BASE + 0x100, CPU_PSW_T);
    run_at(emu, BASE, {0000002});                       /* RTI */
    CHECK(ms0515::internal::cpu(emu).irq_tbit);         /* before the next instruction */
}

TEST_CASE("RTT that sets T waits one instruction") {
    ms0515::Emulator emu;
    emu.reset();
    stack_frame(emu, BASE + 0x100, CPU_PSW_T);
    run_at(emu, BASE, {0000006});                       /* RTT */
    CHECK_FALSE(ms0515::internal::cpu(emu).irq_tbit);
}

TEST_CASE("MTPS cannot set T (UG p. B-5)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).psw = 0;
    run_at(emu, BASE, {0106427, 0000377});              /* MTPS #377 */
    CHECK(ms0515::internal::cpu(emu).psw == 0357);        /* 0377 but T */
}

TEST_CASE("the stack pointer after power-up is 000376 (ES p. 9)") {
    ms0515::Emulator emu;
    emu.reset();
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_SP] == 0376);
}

TEST_CASE("Rn as the source of an (Rn)+ destination is Rn moved (UG B.2)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[0] = BASE + 0x100;
    run_at(emu, BASE, {0010020});                       /* MOV R0,(R0)+ */
    CHECK(emu.readWord(BASE + 0x100) == BASE + 0x102);
    CHECK(ms0515::internal::cpu(emu).r[0] == BASE + 0x102);
}

TEST_CASE("Rn as the source of a -(Rn) destination is Rn moved (UG B.2)") {
    ms0515::Emulator emu;
    emu.reset();
    ms0515::internal::cpu(emu).r[2] = BASE + 0x100;
    emu.writeWord(BASE + 0xFE, 0);
    run_at(emu, BASE, {0074242});                       /* XOR R2,-(R2) */
    CHECK(emu.readWord(BASE + 0xFE) == BASE + 0xFE);
}

/* ── Against the die ─────────────────────────────────────────────────────────
 *
 * The cases below are where the documents leave the behaviour open or
 * contradict each other; the answers are those of the gate-level model of
 * the KR1807VM1 / DC310 die (1801BM1/cpu11, t11), run side by side with the
 * FPGA model of the processor. */

static constexpr uint16_t STACK = 0x3000;
static constexpr uint16_t HANDLER = 0x1100;   /* a vector's service: NOP, BR . */
static constexpr uint16_t HANDLER2 = 0x1200;

/* RAM through the dispatcher, PS 0, SP at STACK, every vector to `fallback`. */
static void die_case(ms0515::Emulator &emu)
{
    emu.reset();
    emu.writeWord(0177400, 0x007F);
    for (uint16_t v = 0; v < 0400; v += 4) {
        emu.writeWord(v, 0x1F00);
        emu.writeWord(v + 2, 0340);
    }
    emit(emu, 0x1F00, {0000777});
    emit(emu, HANDLER, {0000240, 0000777});
    emit(emu, HANDLER2, {0000240, 0000777});
    ms0515::internal::cpu(emu).r[CPU_REG_SP] = STACK;
    ms0515::internal::cpu(emu).psw = 0;
}

static void vector(ms0515::Emulator &emu, uint16_t v, uint16_t pc, uint16_t ps)
{
    emu.writeWord(v, pc);
    emu.writeWord(v + 2, ps);
}

TEST_CASE("JMP with a register destination traps through 4") {
    ms0515::Emulator emu;
    die_case(emu);
    vector(emu, 04, HANDLER, 0340);
    run_at(emu, BASE, {0000100});                       /* JMP R0 */
    emu.stepInstruction();
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER + 2);
    CHECK(emu.readWord(STACK - 4) == BASE + 2);
}

TEST_CASE("JSR with a register destination traps through 4") {
    ms0515::Emulator emu;
    die_case(emu);
    vector(emu, 04, HANDLER, 0340);
    run_at(emu, BASE, {0004500});                       /* JSR R5,R0 */
    emu.stepInstruction();
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER + 2);
    CHECK(emu.readWord(STACK - 4) == BASE + 2);
}

TEST_CASE("JSR SP pushes SP as it is after the push's decrement") {
    ms0515::Emulator emu;
    die_case(emu);
    ms0515::internal::cpu(emu).r[1] = HANDLER;
    run_at(emu, BASE, {0004611});                       /* JSR SP,(R1) */
    CHECK(emu.readWord(STACK - 2) == STACK - 2);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER);
}

TEST_CASE("RTS SP leaves SP holding the word it popped") {
    ms0515::Emulator emu;
    die_case(emu);
    emu.writeWord(STACK, 0x1234);
    run_at(emu, BASE, {0000206});                       /* RTS SP */
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == STACK);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_SP] == 0x1234);
}

TEST_CASE("a trap whose new PS has T traces before its service runs") {
    ms0515::Emulator emu;
    die_case(emu);
    vector(emu, 030, HANDLER, CPU_PSW_T);
    vector(emu, 014, HANDLER2, 0340);
    run_at(emu, BASE, {0104000});                       /* EMT 0 */
    emu.stepInstruction();
    /* EMT's push, then the trace trap's: its PC is the service's first
     * word, not yet run */
    CHECK(emu.readWord(STACK - 4) == BASE + 2);
    CHECK(emu.readWord(STACK - 6) == CPU_PSW_T);
    CHECK(emu.readWord(STACK - 8) == HANDLER);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER2 + 2);
}

TEST_CASE("an interrupt whose new PS has T traces before its service runs") {
    ms0515::Emulator emu;
    die_case(emu);
    vector(emu, CPU_VEC_KEYBOARD, HANDLER, CPU_PSW_T);
    vector(emu, 014, HANDLER2, 0340);
    cpu_interrupt(&ms0515::internal::cpu(emu), 5, CPU_VEC_KEYBOARD);
    run_at(emu, BASE, {0000240});                       /* NOP: the request is seen */
    emu.stepInstruction();
    CHECK(emu.readWord(STACK - 8) == HANDLER);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER2 + 2);
}

TEST_CASE("a request waiting behind a trap is taken before the trap's service runs") {
    ms0515::Emulator emu;
    die_case(emu);
    ms0515::internal::cpu(emu).psw = 0340;
    vector(emu, 030, HANDLER, 0);
    vector(emu, CPU_VEC_KEYBOARD, HANDLER2, 0340);
    cpu_interrupt(&ms0515::internal::cpu(emu), 5, CPU_VEC_KEYBOARD);
    run_at(emu, BASE, {0104000});                       /* EMT 0, at priority 7 */
    emu.stepInstruction();
    CHECK(emu.readWord(STACK - 8) == HANDLER);          /* the EMT service's first word */
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER2 + 2);
}

/* The trace trap is taken at a boundary only while the PS has T: an
 * instruction run under T that leaves a PS without it - an RTI, an RTT, a
 * trap through a vector without T - is not traced. */

static constexpr uint16_t RETURN = 0x1300;          /* NOP, BR . */

/* Run `op` under T with the stack holding RETURN and `ps` to return to. */
static void return_under_t(ms0515::Emulator &emu, uint16_t op, uint16_t ps)
{
    die_case(emu);
    vector(emu, 014, HANDLER2, 0340);
    emit(emu, RETURN, {0000240, 0000777});
    emu.writeWord(STACK, RETURN);
    emu.writeWord(STACK + 2, ps);
    ms0515::internal::cpu(emu).psw = CPU_PSW_T;
    run_at(emu, BASE, {op});
    emu.stepInstruction();
}

TEST_CASE("an RTI run under T to a PS without T is not traced") {
    ms0515::Emulator emu;
    return_under_t(emu, 0000002, 0);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == RETURN + 2);
}

TEST_CASE("an RTT run under T to a PS without T is not traced") {
    ms0515::Emulator emu;
    return_under_t(emu, 0000006, 0);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == RETURN + 2);
}

TEST_CASE("an RTT run under T to a PS with T lets the next instruction run first") {
    ms0515::Emulator emu;
    return_under_t(emu, 0000006, CPU_PSW_T);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == RETURN + 2);   /* the NOP ran */
    emu.stepInstruction();
    CHECK(emu.readWord(STACK) == RETURN + 2);           /* then the trace */
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER2 + 2);
}

TEST_CASE("a trap run under T through a vector without T is not traced") {
    ms0515::Emulator emu;
    die_case(emu);
    vector(emu, 030, HANDLER, 0);
    vector(emu, 014, HANDLER2, 0340);
    ms0515::internal::cpu(emu).psw = CPU_PSW_T;
    run_at(emu, BASE, {0104000});                       /* EMT 0 */
    emu.stepInstruction();
    CHECK(emu.readWord(STACK - 4) == BASE + 2);
    CHECK(ms0515::internal::cpu(emu).r[CPU_REG_PC] == HANDLER + 2);
}

} /* TEST_SUITE */
