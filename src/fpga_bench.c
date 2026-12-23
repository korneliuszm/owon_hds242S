// Bench checks on our gateware (fpga_bench.h; registers: docs/gateware-registers.md). The holds are the only way past
// :DEBug:FPGA's guard for ADC_PHASE, ADC_CLOCK's edge bits and FE_POS, and write nothing else.
#include "fpga_bench.h"

#include <stddef.h>

#include "board.h"
#include "fpga.h"
#include "hot.h"
#include "log.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "trigout.h"

#define R_ID0 0x00U
#define R_ID1 0x04U
#define R_VERSION 0x05U
#define R_SCRATCH 0x09U
#define R_UNLOCK 0x0CU
#define R_OPEN 0x0DU
#define UNLOCK_KEY 0x5A01U  // both images' VERSION low byte is 01
#define R_ADC_CLOCK 0x50U
#define R_ADC_PHASE 0x53U
#define R_FE_POS1 0x62U
#define ID0 0x4648U
#define ID1 0x4453U
#define VERSION_MAP 1U       // the full image's map, scope_hw_fh.c's MAP_VERSION
#define VERSION_BUS 0x8001U  // stage 2's bus-only image (fh_bus_core.v): nothing but the bus and clock
#define OPEN_HW 0x1EU        // OPEN's ADC, front end, attenuator and generator groups
#define CLOCK_KEEP 0x73U // ADC_CLOCK's on, late, routing and A later: never changed here
#define CLOCK_EDGES 0xCU
#define PHASE_MASK 0x3FU
#define FB_HELD_ALL (FB_HELD_POS1 | FB_HELD_POS2 | FB_HELD_PHASE | FB_HELD_EDGES)

static struct {
    unsigned held;
    uint16_t phase0;    // the phase before the hold: the scope never writes it under ours
    uint16_t edges;     // ADC_CLOCK's edge bits as held
    uint32_t steps[4];  // writes a hold made, by its bit's place, for the log
    uint32_t at;        // the last bench command
} B;

bool fpga_bench_ours(void) { return scope_hw == &scope_hw_fh && scope_hw_read_ours(); }

// The holds need the full image's map; the bus test the bus-only image, or the full one with no hardware group open
bool fpga_bench_full_map(void) { return fpga_bench_ours() && fpga_read(R_VERSION) == VERSION_MAP; }
// open: OPEN as found. The test runs locked, so a write aliased onto OPEN can't take (review of 567555df)
static bool bus_safe(uint16_t *open) {
    if (!fpga_bench_ours()) return false;
    uint16_t v = fpga_read(R_VERSION);
    *open = fpga_read(R_OPEN);
    return v == VERSION_BUS || (v == VERSION_MAP && !(*open & OPEN_HW));
}

// Walking ones, walking zeros, then xorshift32 (as gateware/sim/tb/tb_bustop.v); never the keys of reload (B007) and
// of our reset (FA17) as p or ~p: a write aliased onto 0B would reload, locked or not
static inline bool is_key(uint16_t p) { return p == 0xB007U || p == 0x4FF8U || p == 0xFA17U || p == 0x05E8U; }

static inline uint16_t pattern(uint32_t i, uint32_t *x) {
    if (i < 16U) return (uint16_t)(1U << i);
    if (i < 32U) return (uint16_t)~(1U << (i - 16U));
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    uint16_t p = (uint16_t)*x;
    return is_key(p) ? (uint16_t)(p ^ 0x0100U) : p;
}

static void __attribute__((noinline)) bus_error(struct fpga_bus_result *r, uint32_t at, uint8_t reg, uint16_t want,
                                                uint16_t got) {
    if (r->first < 0) {
        r->first = (int32_t)at;
        r->reg = reg;
        r->want = want;
        r->got = got;
    }
    r->errors++;
}

// Hot: back to back as the firmware's own accesses come, so NE's gap between them is the shortest it gets
enum fpga_bench_r fpga_bench_bus(uint32_t n, uint32_t seed, struct fpga_bus_result *r) {
    if (n == 0 || n > FPGA_BENCH_BUS_MAX) return FB_BAD;
    uint16_t open;
    if (!bus_safe(&open)) return FB_NOT_OURS;
    bool unlocked = fpga_read(R_UNLOCK) & 1U;
    fpga_write(R_UNLOCK, 0);
    uint32_t rounds = (n + 3U) / 4U, x = seed ? seed : 0x2545F491U;
    uint16_t keep = fpga_read(R_SCRATCH);
    *r = (struct fpga_bus_result){.first = -1, .accesses = rounds * 4U};
    uint32_t t0 = board_millis();
    for (uint32_t i = 0; i < rounds; i++) {
        uint16_t p = pattern(i, &x), want_id = i & 1U ? ID1 : ID0;
        uint8_t id = i & 1U ? R_ID1 : R_ID0;
        fpga_write(R_SCRATCH, (uint16_t)~p);
        fpga_write(R_SCRATCH, p);
        uint16_t a = fpga_read(id), b = fpga_read(R_SCRATCH);
        if (a != want_id) bus_error(r, 4U * i + 2U, id, want_id, a);
        if (b != p) bus_error(r, 4U * i + 3U, R_SCRATCH, p, b);
        if ((i & 0xFFFU) == 0) board_watchdog_feed();
    }
    r->ms = board_millis() - t0;
    fpga_write(R_SCRATCH, is_key(keep) ? 0U : keep);  // as pattern()
    trigout_relocked();
    if (unlocked) {
        fpga_write(R_UNLOCK, UNLOCK_KEY);
        fpga_write(R_OPEN, open);
    }
    log_printf("bench: bus test, %lu accesses, %lu errors, %lu ms", (unsigned long)r->accesses,
               (unsigned long)r->errors, (unsigned long)r->ms);
    return FB_OK;
}

// ---- the holds ----

static const char *const names[4] = {"CH1 position", "CH2 position", "ADC phase", "ADC edges"};

// Under another gateware (a reload since the hold) these indexes mean other things: the holds are only dropped
SLOW static void give_back(unsigned bits, const char *why) {
    bits &= B.held;
    bool ours = bits && fpga_bench_full_map();
    for (unsigned k = 0; k < 4; k++) {
        if (!(bits & 1U << k)) continue;
        uint16_t v = 0;
        if (!ours) why = "dropped, not our gateware";
        else if (k < 2) fpga_write((uint8_t)(R_FE_POS1 + k), v = scope_fe_pos_dac((int)k + 1));
        else if (k == 2) fpga_write(R_ADC_PHASE, v = B.phase0);
        else {
            v = fpga_read(R_ADC_CLOCK) & CLOCK_KEEP;
            fpga_write(R_ADC_CLOCK, v = (uint16_t)(v | FH_ADC_EDGES(v)));
        }
        log_printf("bench: %s given back (%s): %u, after %lu writes", names[k], why, v, (unsigned long)B.steps[k]);
        B.steps[k] = 0;
    }
    B.held &= ~bits;
    if (!B.held) scope_fe_bench = NULL;
}

// scope.c's call: before the backend writes a position, after a full setup, every poll
SLOW static void scope_writes(unsigned what) {
    give_back(what & (FB_HELD_POS1 | FB_HELD_POS2), "the scope writes it");
    if ((what & SCOPE_FE_SETUP) && (B.held & FB_HELD_EDGES) &&
        (fpga_read(R_ADC_CLOCK) & CLOCK_EDGES) != B.edges)
        give_back(FB_HELD_EDGES, "the scope wrote the ADC clock");
    if ((what & SCOPE_FE_POLL) && board_millis() - B.at > FPGA_BENCH_IDLE_MS)
        give_back(FB_HELD_ALL, "no bench command for 60 s");
}
_Static_assert(SCOPE_FE_POS1 == FB_HELD_POS1 && SCOPE_FE_POS2 == FB_HELD_POS2, "the position bits are shared");

SLOW static void hold(unsigned bit) {
    unsigned k = (unsigned)__builtin_ctz(bit);
    if (!(B.held & bit)) log_printf("bench: %s held", names[k]);
    B.held |= bit;
    B.steps[k]++;
    B.at = board_millis();
    scope_fe_bench = scope_writes;
}

SLOW enum fpga_bench_r fpga_bench_phase(unsigned phase) {
    if (phase > PHASE_MASK) return FB_BAD;
    if (!fpga_bench_full_map()) return FB_NOT_OURS;
    if (!(B.held & FB_HELD_PHASE)) B.phase0 = (uint16_t)(fpga_read(R_ADC_PHASE) & PHASE_MASK);
    fpga_write(R_ADC_PHASE, (uint16_t)phase);
    hold(FB_HELD_PHASE);
    return FB_OK;
}

SLOW enum fpga_bench_r fpga_bench_edges(unsigned a, unsigned b) {
    if (a > 1U || b > 1U) return FB_BAD;
    if (!fpga_bench_full_map()) return FB_NOT_OURS;
    B.edges = (uint16_t)(a << 2 | b << 3);
    fpga_write(R_ADC_CLOCK, (uint16_t)((fpga_read(R_ADC_CLOCK) & CLOCK_KEEP) | B.edges));
    hold(FB_HELD_EDGES);
    return FB_OK;
}

SLOW enum fpga_bench_r fpga_bench_pos(int ch, unsigned value) {
    if ((ch != 1 && ch != 2) || value > FPGA_BENCH_POS_MAX) return FB_BAD;
    if (!fpga_bench_full_map()) return FB_NOT_OURS;
    fpga_write((uint8_t)(R_FE_POS1 + ch - 1), (uint16_t)value);
    hold(ch == 1 ? FB_HELD_POS1 : FB_HELD_POS2);
    return FB_OK;
}

SLOW void fpga_bench_end(void) { give_back(FB_HELD_ALL, "end"); }
SLOW void fpga_bench_touch(void) { B.at = board_millis(); }
unsigned fpga_bench_held(void) { return B.held; }
SLOW unsigned fpga_bench_scope_pos(int ch) { return scope_fe_pos_dac(ch); }
