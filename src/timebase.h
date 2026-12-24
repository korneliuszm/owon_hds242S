// Stock's timebases from 5 ns to 10 s per division (its 20-1000 s dropped) and the window each sets up; hardware-free
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define TIMEBASE_COUNT 29U
#define TIMEBASE_BOOT 16U     // 1 ms, stock's saved setting
#define TIMEBASE_DEPTH 8000U  // 8K record (regs 1A/1B)

// One full setup's timebase registers at 8K depth (docs/re/fpga-registers.md)
struct timebase_acq {
    uint32_t div, start, step, count, pre, post;  // regs 12, 1C, 1E, 20, 15, 17
    uint16_t mul, interp;                          // regs 14, 25
    bool roll;                                     // reg 26
    double rate_msps;                              // 125 x mul / div, as cal_tdelay() takes it
};

// A timebase t is an index of the list, or (our gateware only) a fine one: TIMEBASE_FINE | e << 10 | m, m 100-999,
// m x 10^e / 100 whole ns per division, 5 ns to 10 s, made only by timebase_of_ns, so a value has one t
#define TIMEBASE_FINE 0x8000U
#define TIMEBASE_NS_MIN 5U
#define TIMEBASE_NS_MAX 10000000000ULL
bool timebase_valid(unsigned t);
bool timebase_is_fine(unsigned t);
unsigned timebase_of_ns(uint64_t ns);         // to 3 significant digits and whole ns, within the limits; a list step's index
unsigned timebase_nearest(unsigned t);        // the list's index nearest by ratio
unsigned timebase_fine_step(unsigned t, bool up);  // the next on the 1.0, 1.1 ... 9.9 grid, within the limits

const char *timebase_name(unsigned i);  // stock's names: "5.0ns", "20us", "1.0ms", "10s", fine "3.47us"; "?" invalid
uint64_t timebase_ns(unsigned i);       // per division
double timebase_seconds(unsigned i);
bool timebase_fast(unsigned i);      // 2 us/div and faster: 250 MS/s with one channel on
bool timebase_roll(unsigned i);      // 100 ms/div and slower
bool timebase_forced_roll(unsigned i);  // Timebase > Mode Roll rolls it: TIMEBASE_ROLL_FORCE_FIRST's and slower
double timebase_rate(unsigned i, bool one_channel);  // nominal Sa/s, as stock shows it (50 at 10 s)
void timebase_acq(unsigned i, bool one_channel, struct timebase_acq *a);
// The same with roll decided by the caller (the scope's Timebase > Mode); roll forced on is tested from 20 ms/div
void timebase_acq_roll(unsigned i, bool one_channel, bool roll, struct timebase_acq *a);
#define TIMEBASE_ROLL_FORCE_FIRST 20U  // 20 ms/div: the fastest forced roll seen scrolling on the scope (2026-12-01)
int timebase_find(double seconds);  // index of the step within 0.1 %, else -1
void timebase_fallback_shift(unsigned i, int32_t *r22, uint16_t *r24);  // stock's on this unit, one channel

// Horizontal position h: display columns (25 per division), positive = trigger left of the screen centre.
// Formulas from stock's app, checked against its emulated writes (tests/hpos_cases.h).
uint64_t timebase_col_ps(unsigned i);  // one column's time in ps (s/div / 25)
bool timebase_interp(unsigned i, bool one_channel);  // 5-100 ns-style: a column is a fraction of a sample
// Running: the pre- and post-trigger sample counts (regs 15 and 17) for offset H (DEPTH 8000; 4K isn't modelled)
void timebase_trigger(unsigned i, bool one_channel, unsigned depth, int32_t h, uint32_t *pre, uint32_t *post);
void timebase_hlimits(unsigned i, bool one_channel, unsigned depth, int32_t *lo, int32_t *hi);  // running

// Stopped: the stored record shown at offset H after capture at H_CAP (same timebase)
struct timebase_pan {
    int32_t lo, hi;      // limits for H: the screen centre stays on the record
    int32_t start;       // reg 1C
    uint16_t first, last;  // regs 60 and 61: display columns that have data
};
void timebase_pan(unsigned i, bool one_channel, unsigned depth, int32_t h_cap, int32_t h, struct timebase_pan *p);

