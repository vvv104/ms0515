/*
 * cpu.c — KR1807VM1 (PDP-11) CPU core: init, reset, step, interrupts
 *
 * Instruction dispatch uses a flat 64K-entry function pointer table,
 * indexed by the full 16-bit opcode.  This trades ~512 KB of memory
 * for O(1) dispatch with zero branching overhead.
 *
 * The table is built once by cpu_init_dispatch_table() on first use.
 *
 * Sources:
 *   - PDP-11 Architecture Handbook (DEC, EB-23657-18)
 *   - T-11 User's Guide (EK-DCT11-UG)
 *   - NS4 technical description, section 4.2
 */

#include <ms0515/core/cpu.h>
#include <ms0515/core/board.h>
#include <string.h>
#include <assert.h>

/* ── Internal instruction handler type ────────────────────────────────────── */

typedef void (*cpu_op_handler_t)(ms0515_cpu_t *cpu);

/* Defined in cpu_ops.c */
extern void cpu_ops_init_dispatch_table(cpu_op_handler_t *table);

/* ── Static dispatch table ────────────────────────────────────────────────── */

static cpu_op_handler_t dispatch_table[65536];
static bool dispatch_table_initialized = false;

/* ── Internal helpers ─────────────────────────────────────────────────────── */

/*
 * Push a word onto the stack: SP -= 2, then write word at SP.
 */
static void cpu_push(ms0515_cpu_t *cpu, uint16_t value)
{
    cpu->r[CPU_REG_SP] -= 2;
    board_write_word(cpu->board, cpu->r[CPU_REG_SP], value);
}

/*
 * The level of a request's CP code (NS4 Table 4, the T-11's coding).
 */
static inline int cpu_code_level(int code)
{
    return code >= 014 ? 7 : code >= 010 ? 6 : code >= 4 ? 5 : 4;
}

/*
 * Service an interrupt: push PSW and PC, load new PC and PSW from vector.
 */
static void cpu_service_interrupt(ms0515_cpu_t *cpu, uint16_t vector)
{
    cpu_sample_requests(cpu);   /* the vector's read cycles */
    uint16_t new_pc = board_read_word(cpu->board, vector);
    {
        uint8_t vec8 = (uint8_t)vector;
        BOARD_EVT(cpu->board, MS0515_EVT_TRAP, &vec8, 1);
    }
    cpu_push(cpu, cpu->psw);
    cpu_push(cpu, cpu->r[CPU_REG_PC]);
    cpu->r[CPU_REG_PC] = new_pc;
    /* K1807VM1 PSW is 8 bits; mask vector-side PSW to drop any
     * stray high-byte content that would leak across the ISR. */
    cpu->psw            = board_read_word(cpu->board, vector + 2) & 0377;
    cpu->waiting = false;
    cpu->halted  = false;
    /* A new PS with T traces before the service's first instruction
     * (the die) */
    if (cpu->psw & CPU_PSW_T)
        cpu->irq_tbit = true;
}

/*
 * Check and service pending interrupts.  Returns the service's own clocks:
 * 0 for a trap, whose instruction's figure holds its service; the die's 15
 * microcycles for the trace trap, its 14 and IACK's phi-D clock for an
 * interrupt, HALT's 15 without the fetch's 3 and its ASPI's phi-D for the
 * HALT signal; NO_SERVICE if none.
 */
#define NO_SERVICE        (-1)
#define TRACE_SERVICE     (15 * 3)
#define INTERRUPT_SERVICE (14 * 3 + 1)
#define HALT_SERVICE      (12 * 3 + 1)

static int cpu_check_interrupts(ms0515_cpu_t *cpu)
{
    int priority = cpu_get_priority(cpu);

    /* Non-maskable: HALT signal (highest priority) */
    if (cpu->irq_halt) {
        cpu->irq_halt = false;
        /*
         * HALT pushes PC and PSW to stack, loads restart address (0172004)
         * and PSW = 0340.  Per NS4 tech desc, section 4.5.2.
         */
        cpu_push(cpu, cpu->psw);
        cpu_push(cpu, cpu->r[CPU_REG_PC]);
        cpu->r[CPU_REG_PC] = 0172004;
        cpu->psw = 0340;
        cpu->waiting = false;
        return HALT_SERVICE;
    }

    /* Vector 4: JMP or JSR with a register destination */
    if (cpu->irq_bus_error) {
        cpu->irq_bus_error = false;
        cpu_service_interrupt(cpu, CPU_VEC_BUS_ERROR);
        return 0;
    }

    /* Internal traps — always serviced regardless of priority level */
    if (cpu->irq_reserved) {
        cpu->irq_reserved = false;
        cpu_service_interrupt(cpu, CPU_VEC_RESERVED);
        return 0;
    }
    if (cpu->irq_bpt) {
        cpu->irq_bpt = false;
        cpu_service_interrupt(cpu, CPU_VEC_BPT);
        return 0;
    }
    if (cpu->irq_iot) {
        cpu->irq_iot = false;
        if (cpu->trap_thunk && cpu->trap_thunk(cpu, CPU_VEC_IOT)) {
            return 0;
        }
        cpu_service_interrupt(cpu, CPU_VEC_IOT);
        return 0;
    }
    if (cpu->irq_emt) {
        cpu->irq_emt = false;
        if (cpu->trap_thunk && cpu->trap_thunk(cpu, CPU_VEC_EMT)) {
            return 0;
        }
        cpu_service_interrupt(cpu, CPU_VEC_EMT);
        return 0;
    }
    if (cpu->irq_trap) {
        cpu->irq_trap = false;
        if (cpu->trap_thunk && cpu->trap_thunk(cpu, CPU_VEC_TRAP)) {
            return 0;
        }
        cpu_service_interrupt(cpu, CPU_VEC_TRAP);
        return 0;
    }

    /* T-bit trap: asked for by an instruction begun under T, an RTI or a
     * service that loads T; taken only while the PS has T (the die) - an
     * RTI, an RTT or a trap's vector that clears it drops the request */
    if (cpu->irq_tbit) {
        cpu->irq_tbit = false;
        if (cpu->psw & CPU_PSW_T) {
            cpu_service_interrupt(cpu, CPU_VEC_BPT);
            return TRACE_SERVICE;
        }
    }

    /* External vectored interrupts: the code the processor read off
     * CP0-CP3 in this instruction's read cycles (irq_seen), taken when its
     * level is above the priority.  The level is the code's (17-14 level
     * 7, 13-10 level 6, 7-4 level 5, 3-1 level 4); the PS in the vector is
     * only what the service runs at.  WAIT reads the requests in its
     * priority-input cycle, so a waiting processor looks at them now. */
    if (cpu->waiting)
        cpu_sample_requests(cpu);
    const int code = cpu->irq_seen;
    if (code != 0 && cpu_code_level(code) > priority) {
        cpu->irq_seen      = 0;
        cpu->irq_virq[code] = false;
        cpu_service_interrupt(cpu, cpu->irq_virq_vec[code]);
        return INTERRUPT_SERVICE;
    }

    return NO_SERVICE;
}

/*
 * The board's priority encoder, D96 (К555ИВ3, 3.858.420 Э3 sheet 2): of the
 * latched requests one code goes to CP0-CP3, by the input it is wired to.
 * Its outputs are the CP code, which is the core's line number.
 *
 * The schematic's revision puts the MS 7004 keyboard first (input 9), then
 * the timer (7), the serial port's receiver (5) and transmitter (4), the
 * MS 7007 (3), and the monitor last (2).  Here the monitor comes first and
 * the rest keep that order: with the monitor last, OSA's ^Q never resumes
 * a TYPE held by ^S (its output service asks for itself again before its
 * RTI; the key, taken at that RTI, lowers the priority and the monitor's
 * request nests in it for good), while with the monitor above the keyboard
 * every system of the collection - Omega's two, OSA's, Mihin's, DEC's -
 * resumes at any moment.  The machines differed and were reworked; the
 * ones OSA ran on cannot have had the monitor last.  (lib/tests/
 * test_ctrl_s_q.cpp; docs/kb/KNOWN_ISSUES.md.)
 */
static const uint8_t kEncoderOrder[] = { 2, 5, 11, 9, 8, 3 };

void cpu_sample_requests(ms0515_cpu_t *cpu)
{
    cpu->irq_seen = 0;
    for (size_t i = 0; i < sizeof kEncoderOrder; ++i) {
        if (cpu->irq_virq[kEncoderOrder[i]]) {
            cpu->irq_seen = kEncoderOrder[i];
            return;
        }
    }
}

/* ── Public API ───────────────────────────────────────────────────────────── */

void cpu_init(ms0515_cpu_t *cpu, ms0515_board_t *board)
{
    memset(cpu, 0, sizeof(*cpu));
    cpu->board = board;

    if (!dispatch_table_initialized) {
        cpu_ops_init_dispatch_table(dispatch_table);
        dispatch_table_initialized = true;
    }
}

void cpu_reset(ms0515_cpu_t *cpu)
{
    /*
     * T-11 reset sequence (NS4 tech desc section 4.2.5):
     * On reset the CPU latches the external mode register.  On the
     * MS0515 the mode register bits <15:13> = 111, which selects
     * start address 0172000 and restart address 0172004.  The CPU
     * then begins FETCHING instructions at the start address — it
     * does NOT read an initial PC/PSW pair from that location.
     *
     * So after reset:
     *   PC  = 0172000  (start address, fetched from ROM on next step)
     *   PSW = 0340     (priority 7: the T-11 comes out of reset with
     *                  its priority field set, as it does on the HALT
     *                  restart below.  The ROM's self-test wipes the
     *                  vector page while testing RAM and only lowers
     *                  the priority once the vectors are its own; at
     *                  priority 0 a key pressed during the test takes
     *                  the keyboard interrupt (vector 0130) through a
     *                  vector full of the test pattern and the machine
     *                  runs off into HALT.)
     */
    for (int i = 0; i < 8; i++)
        cpu->r[i] = 0;

    cpu->r[CPU_REG_SP] = 0376;     /* the power-up ASPI loads it (ES p. 9, UG 3.5.2.5) */
    cpu->r[CPU_REG_PC] = 0172000;
    cpu->psw           = 0340;

    cpu->halted  = false;
    cpu->waiting = false;
    cpu->cycles  = 0;

    /* Clear all pending interrupts */
    cpu->irq_halt      = false;
    cpu->irq_bus_error = false;
    cpu->irq_reserved  = false;
    cpu->irq_bpt       = false;
    cpu->irq_iot       = false;
    cpu->irq_emt       = false;
    cpu->irq_trap      = false;
    cpu->irq_tbit      = false;
    memset(cpu->irq_virq, 0, sizeof(cpu->irq_virq));
    cpu->irq_seen = 0;
}

int cpu_step(ms0515_cpu_t *cpu)
{
    if (cpu->halted)
        return 0;

    int prev_prio = cpu_get_priority(cpu);

    /* If waiting (WAIT instruction), only check interrupts */
    if (cpu->waiting) {
        const int service = cpu_check_interrupts(cpu);
        if (service != NO_SERVICE) {
            int now_prio = cpu_get_priority(cpu);
            if (now_prio != prev_prio) {
                uint8_t pl[2] = { (uint8_t)now_prio, (uint8_t)prev_prio };
                BOARD_EVT(cpu->board, MS0515_EVT_PSW, pl, 2);
            }
            return service > 0 ? service : 1;
        }
        return 0;
    }

    /* Check interrupts before fetching next instruction.  A trap or
     * interrupt sequence ends at a boundary as an instruction does, and the
     * processor looks again before it fetches: a request waiting behind a
     * trap is taken before the trap's service runs (the die).  Vectors that
     * chain without end go on at the next step. */
    int services = 0;
    int spent = 0;
    for (int service; (service = cpu_check_interrupts(cpu)) != NO_SERVICE;) {
        spent += service;
        if (++services == 8)
            return spent > 0 ? spent : 1;
    }

    /* T as the instruction begins: it asks for the trace at its end */
    bool tbit_was_set = (cpu->psw & CPU_PSW_T) != 0;

    /* Fetch instruction */
    cpu->instruction_pc = cpu->r[CPU_REG_PC];
    if (cpu->exec_hook) {
        for (int i = 0; i < cpu->exec_hook_count; i++) {
            if (cpu->instruction_pc == cpu->exec_hook_pc[i]) {
                cpu->exec_hook(cpu);
                break;
            }
        }
    }
    cpu_sample_requests(cpu);   /* the fetch's read cycle */
    cpu->instruction    = board_read_word(cpu->board, cpu->r[CPU_REG_PC]);
    cpu->r[CPU_REG_PC] += 2;
    cpu->cycles = 9;   /* Instruction fetch + decode (per K1807VM1 / MAME T11) */

    /* The trace an instruction begun under T asks for, queued before it
     * runs: RTT withdraws it - the instruction it returns to runs first,
     * T or not before it (the die) - and the PS at the boundary decides */
    if (tbit_was_set)
        cpu->irq_tbit = true;

    /* Dispatch */
    dispatch_table[cpu->instruction](cpu);

    int now_prio = cpu_get_priority(cpu);
    if (now_prio != prev_prio) {
        uint8_t pl[2] = { (uint8_t)now_prio, (uint8_t)prev_prio };
        BOARD_EVT(cpu->board, MS0515_EVT_PSW, pl, 2);
    }

    return spent + cpu->cycles;
}

int cpu_execute(ms0515_cpu_t *cpu, int max_cycles)
{
    int total = 0;
    while (total < max_cycles) {
        int c = cpu_step(cpu);
        if (c == 0)
            break;      /* Halted or waiting with no interrupt */
        total += c;
    }
    return total;
}

void cpu_interrupt(ms0515_cpu_t *cpu, int irq, uint16_t vector)
{
    assert(irq >= 0 && irq < 16);
    cpu->irq_virq[irq]     = true;
    cpu->irq_virq_vec[irq] = vector;
}

void cpu_clear_interrupt(ms0515_cpu_t *cpu, int irq)
{
    assert(irq >= 0 && irq < 16);
    cpu->irq_virq[irq] = false;
}
