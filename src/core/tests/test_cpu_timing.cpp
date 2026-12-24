/*
 * test_cpu_timing.cpp — instruction execution times of the KR1807VM1.
 *
 * The numbers come from two DEC documents that agree almost everywhere.
 * The T-11 Engineering Specification (Rev E, Mar 82), Appendix B, gives
 * them in microcycles; the Micro/T-11 User's Manual, Tables A-17..A-21,
 * gives them in microseconds at 7.5 MHz, from a later microcode revision.
 * Both are read in 16-bit bus mode, which is how the MS 0515 wires the
 * processor.  One microcycle is three clocks of the 7.5 MHz input
 * (400 ns) and the core counts clocks, so most expectations below are
 * written as `microcycles * MICROCYCLE`.  Where the two documents differ
 * - RTT and RESET - the die settles it (the gate-level model of the
 * KR1807VM1 / DC310, 1801BM1/cpu11, run beside the FPGA rebuild): RESET
 * takes Appendix B's 39 microcycles, RTT its 8 to a PS without T and the
 * manual's 4.40 us, 11, to one with T - each document gives one case.
 *
 * The manual's tables have separate columns for memory refresh on and
 * off.  The MS 0515 runs its dynamic RAM from the processor's own refresh
 * (mode register bit 9 selects dynamic memory, and the machine's
 * technical description lists REGENERATION among the bus cycles), and
 * refresh adds up to 0.13 us to addressing modes 5, 6 and 7 - one clock,
 * under 3 % of those instructions, and variable, since the manual gives a
 * minimum and a maximum.  We model the refresh-off column, which is the
 * deterministic one, and this note is the record of that choice.
 *
 * Why this matters beyond pedantry: programs of the period time
 * themselves by counting instructions, not by watching a clock.
 * FIREBIRD (LWOW SOFT, 1990) paces every frame with
 *
 *     MOV #177777, R2
 *     SOB R2, .
 *
 * so its speed is exactly our SOB timing.  With SOB charged 9 clocks
 * instead of the specified 18 the whole game ran at double speed and its
 * projectiles were impossible to dodge.  A wrong instruction time is not
 * visible in any screenshot; only a test like this one pins it.
 */

#include <doctest/doctest.h>
#include <cstring>
#include <initializer_list>
#include <utility>

extern "C" {
#include <ms0515/core/board.h>
#include <ms0515/core/cpu.h>
}

namespace {

/* One microcycle = 3 clocks of the 7.5 MHz input (400 ns). */
constexpr int MICROCYCLE = 3;

constexpr uint16_t CODE_BASE  = 01000;
constexpr uint16_t INITIAL_SP = 07000;
constexpr uint16_t DATA_BASE  = 06000;

/*
 * Assemble `words` at CODE_BASE, put `memory`'s (address, word) pairs in
 * place, point the registers at somewhere safe to dereference, and step
 * one instruction.  Returns the clocks it cost.
 */
ms0515_cpu_t &prepare(std::initializer_list<uint16_t> words,
                      std::initializer_list<std::pair<uint16_t, uint16_t>> memory)
{
    static ms0515_board_t board;
    board_init(&board);
    for (const auto &[a, w] : memory)
        board_write_word(&board, a, w);

    uint16_t addr = CODE_BASE;
    for (uint16_t w : words) {
        board_write_word(&board, addr, w);
        addr = (uint16_t)(addr + 2);
    }

    ms0515_cpu_t &cpu = board.cpu;
    cpu.r[CPU_REG_PC] = CODE_BASE;
    cpu.r[CPU_REG_SP] = INITIAL_SP;
    cpu.psw           = 0;
    cpu.halted        = false;
    cpu.waiting       = false;
    for (int i = 0; i < 6; i++)
        cpu.r[i] = DATA_BASE;
    return cpu;
}

int time_of(std::initializer_list<uint16_t> words,
            std::initializer_list<std::pair<uint16_t, uint16_t>> memory = {})
{
    return cpu_step(&prepare(words, memory));
}

}  // namespace

TEST_SUITE("CPU instruction timing (T-11, 16-bit mode)") {

/* ── Double operand: source mode time + destination mode time ───────────── */

/* These already matched the table and are pinned so they keep matching. */
TEST_CASE("double operand: MOV over the addressing modes") {
    CHECK(time_of({0010001}) == (3 + 1) * MICROCYCLE);   /* MOV R0,R1      */
    CHECK(time_of({0011011}) == (5 + 4) * MICROCYCLE);   /* MOV (R0),(R1)  */
    CHECK(time_of({0016061, 0, 0}) == (8 + 7) * MICROCYCLE);  /* MOV X(R0),X(R1) */
}

/* Table A-18 gives MOV(B) one row: a byte into a register costs the
 * destination's microcycle as a word does (the die agrees). */
TEST_CASE("double operand: MOVB into a register") {
    CHECK(time_of({0110001}) == (3 + 1) * MICROCYCLE);   /* MOVB R0,R1    */
    CHECK(time_of({0111001}) == (5 + 1) * MICROCYCLE);   /* MOVB (R0),R1  */
}

/* CMP and BIT produce no output, so the table gives them their own, one
 * microcycle shorter, destination column - but the instruction as a whole
 * is still one microcycle longer than the operands alone account for. */
TEST_CASE("double operand: CMP and BIT") {
    CHECK(time_of({0020001}) == (3 + 1) * MICROCYCLE);   /* CMP R0,R1 */
    CHECK(time_of({0030001}) == (3 + 1) * MICROCYCLE);   /* BIT R0,R1 */
    CHECK(time_of({0021011}) == (5 + 3) * MICROCYCLE);   /* CMP (R0),(R1) */
}

/* ── Single operand ─────────────────────────────────────────────────────── */

TEST_CASE("single operand: CLR, TST, MFPS, MTPS") {
    CHECK(time_of({0005000}) ==  4 * MICROCYCLE);   /* CLR R0    */
    CHECK(time_of({0005010}) ==  7 * MICROCYCLE);   /* CLR (R0)  */
    CHECK(time_of({0005700}) ==  4 * MICROCYCLE);   /* TST R0    */
    CHECK(time_of({0005710}) ==  6 * MICROCYCLE);   /* TST (R0)  */
    CHECK(time_of({0106700}) ==  4 * MICROCYCLE);   /* MFPS R0   */
    CHECK(time_of({0106400}) ==  8 * MICROCYCLE);   /* MTPS R0   */
    CHECK(time_of({0106410}) == 10 * MICROCYCLE);   /* MTPS (R0) */
}

/* ── Branches: the same whether taken or not ────────────────────────────── */

TEST_CASE("branches cost the same taken and not taken") {
    CHECK(time_of({0000400}) == 4 * MICROCYCLE);   /* BR  .+2, always taken */
    CHECK(time_of({0001400}) == 4 * MICROCYCLE);   /* BEQ .+2, Z clear      */
}

/* ── Jumps and subroutines ──────────────────────────────────────────────── */

TEST_CASE("SOB, JMP, JSR, RTS") {
    CHECK(time_of({0077001}) == 6 * MICROCYCLE);      /* SOB R0, .-2   */
    CHECK(time_of({0000110}) == 5 * MICROCYCLE);      /* JMP (R0)      */
    CHECK(time_of({0000120}) == 6 * MICROCYCLE);      /* JMP (R0)+     */
    CHECK(time_of({0000160, 0}) == 7 * MICROCYCLE);   /* JMP X(R0)     */
    CHECK(time_of({0004710}) == 9 * MICROCYCLE);      /* JSR PC,(R0)   */
    CHECK(time_of({0004760, 0}) == 11 * MICROCYCLE);  /* JSR PC,X(R0)  */
    CHECK(time_of({0000205}) == 7 * MICROCYCLE);      /* RTS R5        */
}

/* ── Traps and returns from them ────────────────────────────────────────── */

/* The trap instructions' figure covers the whole service - pushing PS and
 * PC and loading both from the vector - which this core does inside the
 * same step, charging nothing extra for it. */
TEST_CASE("EMT, RTI and RTT") {
    CHECK(time_of({0104000}) == 16 * MICROCYCLE);   /* EMT 0 */
    CHECK(time_of({0000002}) ==  8 * MICROCYCLE);   /* RTI   */
    CHECK(time_of({0000006}) ==  8 * MICROCYCLE);   /* RTT, Appendix B */
    /* RTT to a PS with T: the manual's 4.40 us (the die) */
    CHECK(time_of({0000006}, {{INITIAL_SP + 2, CPU_PSW_T}}) == 11 * MICROCYCLE);
}

/* ── Miscellaneous and condition codes ──────────────────────────────────── */

/* HALT and RESET end in an ASPI, whose phi-D adds a clock to their
 * microcycles (the die). */
TEST_CASE("NOP, the condition-code group, MFPT, HALT, WAIT and RESET") {
    CHECK(time_of({0000240}) ==  6 * MICROCYCLE);   /* NOP   */
    CHECK(time_of({0000241}) ==  6 * MICROCYCLE);   /* CLC   */
    CHECK(time_of({0000261}) ==  6 * MICROCYCLE);   /* SEC   */
    CHECK(time_of({0000007}) ==  5 * MICROCYCLE);   /* MFPT  */
    CHECK(time_of({0000000}) == 15 * MICROCYCLE + 1);   /* HALT, the die (App. B: 14) */
    CHECK(time_of({0000001}) ==  4 * MICROCYCLE);   /* WAIT  */
    CHECK(time_of({0000005}) == 39 * MICROCYCLE + 1);   /* RESET, Appendix B */
}

/* Appendix B has no row for these; the die takes a reserved code's trap
 * in 17 microcycles, a JMP or JSR with a register destination's in 16, as
 * EMT's.  The trap's service is in the figure, as with EMT. */
TEST_CASE("the traps of a reserved code and of JMP/JSR Rn") {
    const uint16_t kinds[] = {0000010, 0000210, 0000230, 0006400, 0006500, 0006600, 0007000,
                              0070000, 0071000, 0072000, 0073000, 0075000, 0076000,
                              0106500, 0106600, 0107000, 0170000};
    for (uint16_t reserved : kinds) {
        CAPTURE(reserved);
        CHECK(time_of({reserved}) == 17 * MICROCYCLE);   /* each kind of reserved code */
    }
    CHECK(time_of({0000100}) == 16 * MICROCYCLE);   /* JMP R0          */
    CHECK(time_of({0004500}) == 16 * MICROCYCLE);   /* JSR R5,R0       */
}

/* A service that is no instruction's - the trace trap, an interrupt -
 * costs its own microcycles, on top of the instruction the step then runs.
 * Appendix B gives none; the die takes 15 for the trace trap and 14 and
 * IACK's phi-D clock for an interrupt, after an instruction or out of WAIT;
 * the HALT signal's service is HALT's without its fetch, 12 and a clock. */
TEST_CASE("the trace trap's, an interrupt's and the HALT signal's own service") {
    constexpr uint16_t HANDLER = 02000;
    const std::initializer_list<std::pair<uint16_t, uint16_t>> memory = {
        {014, HANDLER}, {016, 0340}, {HANDLER, 0000240}};

    ms0515_cpu_t &traced = prepare({0000240}, memory);
    traced.psw = CPU_PSW_T;
    CHECK(cpu_step(&traced) == 6 * MICROCYCLE);              /* NOP under T  */
    CHECK(cpu_step(&traced) == (15 + 6) * MICROCYCLE);       /* trace, NOP   */

    const auto requested = {std::pair<uint16_t, uint16_t>{0210, HANDLER},
                            {0212, 0340}, {HANDLER, 0000240}};
    ms0515_cpu_t &cpu = prepare({0000240}, requested);
    cpu_interrupt(&cpu, 011, 0210);
    CHECK(cpu_step(&cpu) == 6 * MICROCYCLE);                 /* NOP samples  */
    CHECK(cpu_step(&cpu) == (14 + 6) * MICROCYCLE + 1);      /* IACK..., NOP */

    ms0515_cpu_t &waiting = prepare({0000240}, requested);
    waiting.waiting = true;
    cpu_interrupt(&waiting, 011, 0210);
    CHECK(cpu_step(&waiting) == 14 * MICROCYCLE + 1);        /* out of WAIT  */

    /* the HALT signal: HALT's service, its ASPI's phi-D included */
    ms0515_cpu_t &halted = prepare({0000240}, {});
    halted.waiting = true;
    halted.irq_halt = true;
    CHECK(cpu_step(&halted) == 12 * MICROCYCLE + 1);
}

/* ── Cross-check against the machine's own documentation ────────────────── */

/*
 * The KR1807VM1 is a clone, so the DEC appendix is not by itself proof
 * that the Soviet part keeps the same times.  The MS 0515 technical
 * description (NS4, Table 2) settles it where it is specific:
 *
 *   base microcycle, ns                                  400
 *   performance, M short operations/s, at least          0.5
 *   execution time of single-operand instructions
 *   "of the clear kind", us, at most                     1.6
 *
 * 1.6 us is exactly the four microcycles Appendix B gives a single-operand
 * instruction in mode 0, and 0.5 M short operations a second is met by the
 * four microcycles of a register-to-register double operand (0.625 M).
 */
TEST_CASE("the times the machine's own technical description quotes") {
    const double us_per_clock = 1.0 / 7.5;                  /* 7.5 MHz */
    CHECK(time_of({0005000}) * us_per_clock == doctest::Approx(1.6));  /* CLR R0 */
    CHECK(MICROCYCLE * us_per_clock == doctest::Approx(0.4));          /* microcycle */

    const double short_ops_per_second = 1e6 / (time_of({0060001}) * us_per_clock);
    CHECK(short_ops_per_second >= 0.5e6);                   /* ADD R0,R1 */
}

/* ── The loop that started all this ─────────────────────────────────────── */

/* FIREBIRD's frame delay, spelled out: 65535 passes of a two-word loop.
 * At the specified 18 clocks a pass this is 157 ms - just under eight
 * frames of the 50 Hz machine.  Charging SOB 9 clocks halved it, and the
 * game ran at double speed. */
TEST_CASE("a SOB delay loop takes the time the hardware would take") {
    const int pass = time_of({0077001});
    CHECK(pass == 18);
    const double seconds = 65535.0 * pass / 7500000.0;
    CHECK(seconds == doctest::Approx(0.157).epsilon(0.01));
}

}  // TEST_SUITE
