// Our gateware's trigger kinds through scope.c and scope_hw_fh.c on the Verilated core (gw_model.h): each kind fires
// on a stream that should fire it and not on one that shouldn't, each direction, the widths at the limits at 8 and 4
// ns, the pulse width's record meets its condition, holdoff spaces the triggers it counts, T1, T2 and HOLD follow the
// trigger's sample when the timebase changes, roll gives way to triggered records, Auto waits for the kind's time,
// Either takes both edges, noise on a slow edge triggers the wrong way without noise reject and not with it, and the
// corners of AC coupling (by a step) and LF reject (by a step and sines).
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "gw_model.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) { gw_write(index, value); }
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    if (!getenv("GW_DEBUG")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---- CH1's stream: a period of PER samples, LOW outside the shape, from sample GO on (low before). A sample is a
// clock (lane A; CH2 on lane B is 0), or interleaved (ILV) half a clock, lane A's then lane B's ----

enum shape { S_FLAT, S_PULSE, S_TRIANGLE, S_BURST, S_CODED, S_SAW, S_RAMP, S_SINE };
static struct stim {
    enum shape shape;
    int per, width, low, high;  // samples; ADC counts
    int every, wide;            // S_PULSE: every EVERY-th pulse WIDE samples (0: none); S_BURST: EVERY edges per period
    int skew;                   // samples the stream starts later
    int noise;                  // S_RAMP: up to so many counts either way, from GO on
    bool ilv;
    uint64_t go;
} st;

static int value(uint64_t clock) {
    if (clock < st.go || st.shape == S_FLAT) return st.shape == S_SINE ? 0 : st.low;
    uint64_t per = st.per ? (uint64_t)st.per : 1U, t = clock - st.go, k = t / per;
    int ph = (int)(t % per);
    switch (st.shape) {
    case S_PULSE: return ph < (st.every && k % (uint64_t)st.every == 0 ? st.wide : st.width) ? st.high : st.low;
    case S_TRIANGLE: {  // up over WIDTH clocks, down over as many, LOW for the rest
        int up = ph < st.width ? ph : ph < 2 * st.width ? 2 * st.width - ph : 0;
        return st.low + (st.high - st.low) * up / st.width;
    }
    case S_BURST: return ph < st.every * st.width * 2 && (ph / st.width) % 2 == 0 ? st.high : st.low;
    case S_SAW: {  // up over WIDTH samples, down over WIDE, LOW for the rest
        int up = ph < st.width ? ph * st.wide : ph < st.width + st.wide ? (st.width + st.wide - ph) * st.width : 0;
        return st.low + (st.high - st.low) * up / (st.width * st.wide);
    }
    case S_RAMP: {  // once from LOW to HIGH over WIDTH samples, then HIGH; noise even over +-NOISE
        uint32_t h = (uint32_t)t * 2654435761U;
        h = (h ^ h >> 15) * 2246822519U;
        int n = (int)((h ^ h >> 13) % (2U * (unsigned)st.noise + 1U)) - st.noise;
        return (t < (uint64_t)st.width ? st.low + (st.high - st.low) * (int)t / st.width : st.high) + n;
    }
    case S_SINE: return (int)lrint(st.high * sin(6.283185307179586 * ph / (double)per));  // from 0 up
    default: return ph < 4 + (int)(k % 64) ? st.high : st.low;  // S_CODED: pulse k's width tells k (mod 64)
    }
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    s->a_rise = s->a_fall = (uint8_t)(int8_t)value(st.ilv ? 2 * clock : clock);
    s->b_rise = s->b_fall = st.ilv ? (uint8_t)(int8_t)value(2 * clock + 1) : 0;
}

// ---- helpers ----

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;
}

// A Single on the stream ST (pulses from the capture's start on); true if it triggered within US microseconds
static bool single(struct stim s, uint32_t us) {
    st = s;
    st.go = UINT64_MAX;  // quiet until the capture has started
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    uint64_t end = gw_time_ns() + 5000000U;
    while ((fpga_read(0x1A) & 7) < 2 && gw_time_ns() < end) gw_run_clocks(8);
    st.go = (gw_clocks() + 16) * (s.ilv ? 2U : 1U) + (uint64_t)s.skew;
    end = gw_time_ns() + (uint64_t)us * 1000U;
    while (!stopped() && gw_time_ns() < end) scope_poll();
    return stopped();
}

static int8_t rec1[DEEP_LEN];
static struct scope_window win;

// The record of the Single that fired: the high run that ends (FROM_END) or starts at the trigger, in samples
static int run_at(bool from_end) {
    CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
    scope_window(&win);
    int i = (int)win.trig, n = 0;
    if (from_end) {
        while (i > 0 && rec1[i] <= 0) i--;  // the last high sample before the closing crossing
        while (i > 0 && rec1[i] > 0) i--, n++;
    } else {
        while (i < (int)DEEP_LEN - 1 && rec1[i] <= 0) i++;
        while (i < (int)DEEP_LEN - 1 && rec1[i] > 0) i++, n++;
    }
    return n;
}

static int32_t uv(int counts) { return counts * 8000; }  // 200 mV/div: 25 counts a division, 8 mV a count

static uint32_t reg32(uint8_t lo) { return fpga_read(lo) | (uint32_t)fpga_read((uint8_t)(lo + 1)) << 16; }

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    scope_init();
    scope_set_depth(8000);  // a set length: the timebases' own rates, which this test computes with
    CHECK(scope_hw == &scope_hw_fh && scope_can_trig_kinds());
    scope_set_range_ch(1, 4);  // 200 mV/div
    scope_set_range_ch(2, 4);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    gw_adc_source(adc, NULL);
    scope_set_display(2, true);  // two channels at 5 us/div: a sample a clock, 8 ns
    scope_set_timebase(9);
    scope_set_trigger_uv(0);
}

// ---- tests ----

static void edge_and_pulse(void) {
    const struct stim flat = {.shape = S_FLAT, .low = -60};
    const struct stim square = {.shape = S_PULSE, .per = 200, .width = 100, .low = -60, .high = 60};
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE));
    CHECK((fpga_read(0x30) >> 4 & 7) == 0);
    CHECK(single(square, 300));
    CHECK(!single(flat, 300));

    // Pulse width over 1 us (126 samples or more): 50-clock pulses don't; every fourth 200 clocks wide fires,
    // the record's pulse before the trigger as wide
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_trig_when(SCOPE_WHEN_GREATER));
    CHECK(scope_set_trig_time(false, 1000));
    CHECK((fpga_read(0x30) >> 4 & 7) == 1 && fpga_read(0x34) == 1 && reg32(0x35) == 126);
    struct stim narrow = {.shape = S_PULSE, .per = 400, .width = 50, .low = -60, .high = 60};
    CHECK(!single(narrow, 300));
    struct stim some_wide = narrow;
    some_wide.every = 4, some_wide.wide = 200;
    CHECK(single(some_wide, 300));
    int w = run_at(true);
    printf("pulse > 1 us: fired, the pulse before the trigger %d samples\n", w);
    CHECK(w >= 195 && w <= 205);

    // Less than 300 ns (under 38 samples): 50-clock pulses don't, 20-clock ones do
    CHECK(scope_set_trig_when(SCOPE_WHEN_LESS) && scope_set_trig_time(true, 300));
    CHECK(fpga_read(0x34) == 0 && reg32(0x35) == 38);
    CHECK(!single(narrow, 300));
    struct stim short_p = narrow;
    short_p.width = 20;
    CHECK(single(short_p, 300));
    w = run_at(true);
    printf("pulse < 300 ns: fired, the pulse %d samples\n", w);
    CHECK(w >= 18 && w <= 22);

    // Inside 400 ns to 1 us (51 to 125 samples): 20 and 200 clocks don't, 80 among them does
    CHECK(scope_set_trig_when(SCOPE_WHEN_INSIDE) && scope_set_trig_time(false, 400) && scope_set_trig_time(true, 1000));
    CHECK(fpga_read(0x34) == 2 && reg32(0x35) == 51 && reg32(0x37) == 125);
    struct stim outside = {.shape = S_PULSE, .per = 400, .width = 20, .low = -60, .high = 60, .every = 2, .wide = 200};
    CHECK(!single(outside, 300));
    struct stim mixed = outside;
    mixed.every = 3, mixed.wide = 80;
    CHECK(single(mixed, 300));
    w = run_at(true);
    printf("pulse inside 400 ns-1 us: fired, the pulse %d samples\n", w);
    CHECK(w >= 78 && w <= 82);
}

// Runt, window and slope between -20 and +40 counts (the second level set below the first, as either may be)
static void two_levels(void) {
    scope_set_trigger_uv(uv(40));
    CHECK(scope_set_trig_kind(SCOPE_TK_RUNT));
    CHECK(scope_set_trigger2_uv(uv(-20)));
    CHECK((int8_t)fpga_read(0x31) == 40 && (int8_t)fpga_read(0x33) == -20);
    CHECK((fpga_read(0x30) >> 4 & 7) == 2);
    struct stim full = {.shape = S_PULSE, .per = 200, .width = 80, .low = -60, .high = 70};
    struct stim runt = full;
    runt.high = 10;
    CHECK(!single(full, 300));
    CHECK(single(runt, 300));

    CHECK(scope_set_trig_kind(SCOPE_TK_WINDOW));
    struct stim below = full;  // between -60 and -40: never in the band
    below.high = -40;
    struct stim enters = full;
    enters.high = 0;
    CHECK(!single(below, 300));
    CHECK(single(enters, 300));

    // Slope from -20 to +40 taking 400 ns or more (51 samples): over 15 clocks no, over 150 yes
    CHECK(scope_set_trig_kind(SCOPE_TK_SLOPE) && scope_set_trig_when(SCOPE_WHEN_GREATER));
    CHECK(scope_set_trig_time(false, 400));
    CHECK(fpga_read(0x34) == 1 && reg32(0x35) == 51);
    struct stim fast = {.shape = S_TRIANGLE, .per = 600, .width = 30, .low = -70, .high = 70};
    struct stim slow = fast;
    slow.width = 300;
    CHECK(!single(fast, 300));
    CHECK(single(slow, 300));
    scope_set_trigger_uv(0);
}

// Timeout: high for 2 us (250 samples) after rising; the Nth edge: the third rising edge after 2 us without one
static void timeout_and_nth(void) {
    CHECK(scope_set_trig_kind(SCOPE_TK_TIMEOUT) && scope_set_trig_time(false, 2000));
    CHECK((fpga_read(0x30) >> 4 & 7) == 5 && reg32(0x35) == 250);
    struct stim brief = {.shape = S_PULSE, .per = 200, .width = 100, .low = -60, .high = 60};
    struct stim held = {.shape = S_PULSE, .per = 600, .width = 400, .low = -60, .high = 60};
    CHECK(!single(brief, 300));
    CHECK(single(held, 300));
    int w = run_at(true);
    printf("timeout 2 us: fired, high %d samples up to the trigger\n", w);
    CHECK(w >= 249 && w <= 252);

    CHECK(scope_set_trig_kind(SCOPE_TK_NTH) && scope_set_nth(3));
    CHECK((fpga_read(0x30) >> 4 & 7) == 6 && fpga_read(0x3B) == 3 && reg32(0x35) == 250);
    struct stim two = {.shape = S_BURST, .per = 700, .width = 20, .low = -60, .high = 60, .every = 2};
    struct stim three = two;
    three.every = 3;
    CHECK(!single(two, 300));
    CHECK(single(three, 300));
    CHECK(scope_set_nth(SCOPE_TRIG_NTH_DEFAULT));
}

// Holdoff: an edge every 800 ns, pulse k of 4 + k % 64 clocks. Without it the trigger is the first pulse after the
// arming, k0; with it the triggers counted from the first after the start (pulse 0) are HOLD samples apart at least,
// so the one taken is the first multiple of 13 (10 us) or 4 (3 us) from k0. Three skews move k0.
static void holdoff(void) {
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE));
    static const struct {
        uint32_t ns;
        unsigned hold, every;
    } cases[] = {{10000, 1250, 13}, {3000, 375, 4}};
    for (int skew = 0; skew < 300; skew += 100) {
        const struct stim coded = {.shape = S_CODED, .per = 100, .low = -60, .high = 60, .skew = skew};
        CHECK(scope_set_holdoff(0));
        CHECK(single(coded, 300));
        int k0 = run_at(false) - 4;
        for (unsigned c = 0; c < 2; c++) {
            int every = (int)cases[c].every, want = (k0 + every - 1) / every * every;
            CHECK(scope_set_holdoff(cases[c].ns));
            CHECK(reg32(0x39) == cases[c].hold);
            CHECK(single(coded, 300));
            int k = run_at(false) - 4;
            printf("skew %d: holdoff %u ns, the trigger on pulse %d (without: %d, want %d)\n", skew,
                   (unsigned)cases[c].ns, k, k0, want);
            CHECK(k == want);
        }
    }
    CHECK(scope_set_holdoff(0) && reg32(0x39) == 0);
}

// T1, T2 and HOLD in the trigger's samples: 8 ns with two channels at 5 us/div, 4 ns with one interleaved
static void recomputed(void) {
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_trig_when(SCOPE_WHEN_INSIDE));
    CHECK(scope_set_trig_time(false, 1000) && scope_set_trig_time(true, 3000) && scope_set_holdoff(2000));
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // running: each capture's start writes the counts
    CHECK(scope_trig_step_ns() == 8 && reg32(0x35) == 126 && reg32(0x37) == 375 && reg32(0x39) == 250);
    scope_set_display(2, false);
    scope_set_timebase(5);  // one channel at 200 ns/div: interleaved
    for (int k = 0; k < 200; k++) scope_poll();
    printf("one channel, 200 ns/div: the trigger's sample %u ns, T1 %u, T2 %u, HOLD %u\n", scope_trig_step_ns(),
           (unsigned)reg32(0x35), (unsigned)reg32(0x37), (unsigned)reg32(0x39));
    CHECK(scope_trig_step_ns() == 4 && (fpga_read(0x11) & 3) == 2);
    CHECK(reg32(0x35) == 251 && reg32(0x37) == 750 && reg32(0x39) == 500);
    scope_set_display(2, true);
    scope_set_timebase(9);
    for (int k = 0; k < 200; k++) scope_poll();
    CHECK(scope_trig_step_ns() == 8 && reg32(0x35) == 126 && reg32(0x37) == 375 && reg32(0x39) == 250);
    CHECK(scope_set_holdoff(0) && scope_set_trig_kind(SCOPE_TK_EDGE));
    CHECK((fpga_read(0x30) >> 4 & 7) == 0);
}

// A stream of NARROW-sample pulses (or dips) with every fourth W samples wide: fires or not
static bool every_fourth(int narrow, int w, bool dips, bool ilv) {
    struct stim p = {.shape = S_PULSE, .per = 600, .width = narrow, .low = -60, .high = 60, .every = 4, .wide = w,
                     .ilv = ilv};
    if (dips) p.low = 60, p.high = -60;
    return single(p, 300);
}

// The limits at 8 ns (two channels at 5 us/div) and 4 ns (one channel at 200 ns/div, interleaved): a strict limit of
// a whole number of samples neither fires at it nor misses one sample past it, either polarity
static void boundaries(void) {
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_trig_time(false, 1000) && scope_set_trig_time(true, 300));
    for (int ilv = 0; ilv < 2; ilv++) {
        int k = ilv ? 2 : 1;  // samples a clock
        if (ilv) {
            scope_set_display(2, false);
            scope_set_timebase(5);
        }
        for (int neg = 0; neg < 2; neg++) {
            scope_set_edge(neg);
            CHECK(scope_set_trig_when(SCOPE_WHEN_GREATER));
            bool at = every_fourth(50 * k, 125 * k, neg, ilv), past = every_fourth(50 * k, 125 * k + 1, neg, ilv);
            CHECK(scope_set_trig_when(SCOPE_WHEN_LESS));  // under 300 ns: 37.5 samples at 8 ns, 75 at 4
            bool under = every_fourth(50 * k, ilv ? 74 : 37, neg, ilv);
            bool at_up = every_fourth(50 * k, ilv ? 75 : 38, neg, ilv);
            printf("%d ns, %s: > 1 us at it %d, a sample past %d; < 300 ns under %d, at the next sample %d\n", 8 / k,
                   neg ? "negative" : "positive", at, past, under, at_up);
            CHECK(!at && past && under && !at_up);
        }
    }
    scope_set_edge(false);
    scope_set_display(2, true);
    scope_set_timebase(9);
}

// Outside 400 ns to 1 us, Inside and Outside with the limits swapped (OpenOSC sorts them), Any
static void conditions(void) {
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE));
    struct stim inside = {.shape = S_PULSE, .per = 400, .width = 80, .low = -60, .high = 60};
    struct stim narrow = inside, wide = inside;
    narrow.every = 3, narrow.wide = 20;
    wide.every = 3, wide.wide = 200;
    for (int swap = 0; swap < 2; swap++) {
        CHECK(scope_set_trig_time(swap, 400) && scope_set_trig_time(!swap, 1000));
        CHECK(scope_set_trig_when(SCOPE_WHEN_OUTSIDE));
        printf("outside %s: T1 %u, T2 %u\n", swap ? "swapped" : "in order", (unsigned)reg32(0x35),
               (unsigned)reg32(0x37));
        CHECK(fpga_read(0x34) == 3 && reg32(0x35) == 50 && reg32(0x37) == 126);
        CHECK(!single(inside, 300) && single(narrow, 300) && single(wide, 300));
        CHECK(scope_set_trig_when(SCOPE_WHEN_INSIDE));
        CHECK(fpga_read(0x34) == 2 && reg32(0x35) == 51 && reg32(0x37) == 125);
        struct stim out = narrow;
        out.width = 200;  // 200 and 20: never inside
        CHECK(single(inside, 300) && !single(out, 300));
    }
    CHECK(scope_set_trig_when(SCOPE_WHEN_ANY));
    CHECK(fpga_read(0x34) == 1 && reg32(0x35) == 0);
    struct stim brief = inside;
    brief.width = 3;
    CHECK(single(brief, 300));
    CHECK(scope_set_trig_time(false, SCOPE_TRIG_LOW_NS) && scope_set_trig_time(true, SCOPE_TRIG_UP_NS));
}

// The other direction of each kind: a low pulse, a runt downwards, leaving the window, a falling slope, a level that
// stays low, the third falling edge
static void negatives(void) {
    scope_set_edge(true);
    CHECK((fpga_read(0x30) & 3) == 1);
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_trig_when(SCOPE_WHEN_GREATER));
    CHECK(!every_fourth(50, 50, true, false) && every_fourth(50, 200, true, false));

    scope_set_trigger_uv(uv(40));
    CHECK(scope_set_trig_kind(SCOPE_TK_RUNT) && scope_set_trigger2_uv(uv(-20)));
    struct stim full = {.shape = S_PULSE, .per = 200, .width = 80, .low = 70, .high = -60};  // dips from +70
    struct stim runt = full;
    runt.high = 10;
    CHECK(!single(full, 300) && single(runt, 300));
    struct stim up_runt = {.shape = S_PULSE, .per = 200, .width = 80, .low = -60, .high = 10};
    CHECK(!single(up_runt, 300));

    CHECK(scope_set_trig_kind(SCOPE_TK_WINDOW));
    struct stim stays = {.shape = S_PULSE, .per = 200, .width = 80, .low = 0, .high = 30};  // inside the band
    struct stim leaves = stays;
    leaves.high = 70;
    CHECK(!single(stays, 300) && single(leaves, 300));

    CHECK(scope_set_trig_kind(SCOPE_TK_SLOPE) && scope_set_trig_when(SCOPE_WHEN_GREATER));
    CHECK(scope_set_trig_time(false, 400));
    struct stim slow_down = {.shape = S_SAW, .per = 600, .width = 15, .wide = 300, .low = -70, .high = 70};
    struct stim slow_up = slow_down;
    slow_up.width = 300, slow_up.wide = 15;
    CHECK(single(slow_down, 300) && !single(slow_up, 300));
    scope_set_trigger_uv(0);
    CHECK(scope_set_trigger2_uv(0));

    CHECK(scope_set_trig_kind(SCOPE_TK_TIMEOUT) && scope_set_trig_time(false, 2000));
    struct stim brief = {.shape = S_PULSE, .per = 200, .width = 100, .low = 60, .high = -60};
    struct stim held = {.shape = S_PULSE, .per = 600, .width = 400, .low = 60, .high = -60};
    CHECK(!single(brief, 300) && single(held, 300));

    CHECK(scope_set_trig_kind(SCOPE_TK_NTH) && scope_set_nth(3));
    struct stim two = {.shape = S_BURST, .per = 700, .width = 20, .low = 60, .high = -60, .every = 2};
    struct stim three = two;
    three.every = 3;
    CHECK(!single(two, 300) && single(three, 300));
    CHECK(scope_set_nth(SCOPE_TRIG_NTH_DEFAULT) && scope_set_trig_time(false, SCOPE_TRIG_LOW_NS));
    scope_set_edge(false);
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE));
}

// At 100 ms/div (rolling with Edge) another kind takes triggered records, as OpenOSC's; Edge rolls again
// (provisional, 2026-12-19: chosen for the owner, to confirm)
static void roll_kinds(void) {
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(22);
    CHECK((fpga_read(0x11) & 0x40) && scope_hoff_rolling());
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE));
    CHECK(!(fpga_read(0x11) & 0x40) && !scope_hoff_rolling() && (fpga_read(0x30) >> 4 & 7) == 1);
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE));
    CHECK((fpga_read(0x11) & 0x40) && scope_hoff_rolling());
    scope_set_timebase(9);
    CHECK(!(fpga_read(0x11) & 0x40));
}

// Auto's own trigger waits one screen's time (at least 100 ms) and the kind's time: its limit, idle or level time and
// the holdoff (review of 3b7d0776). A level rising 80 ms after the arming and held 30 ms is a real trigger at 110 ms.
static void auto_wait(void) {
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    const uint32_t ms = 125000U;  // ACQ_WAIT's clocks a ms
    CHECK(reg32(0x16) == 100 * ms);
    CHECK(scope_set_trig_time(false, 2000000) && scope_set_trig_time(true, 3000000));
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_trig_when(SCOPE_WHEN_GREATER) && reg32(0x16) == 102 * ms);
    CHECK(scope_set_trig_when(SCOPE_WHEN_LESS) && reg32(0x16) == 103 * ms);
    CHECK(scope_set_trig_when(SCOPE_WHEN_OUTSIDE) && reg32(0x16) == 103 * ms);
    CHECK(scope_set_trig_when(SCOPE_WHEN_ANY) && reg32(0x16) == 100 * ms);
    CHECK(scope_set_trig_kind(SCOPE_TK_NTH) && reg32(0x16) == 102 * ms);
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_holdoff(5000000) && reg32(0x16) == 105 * ms);
    CHECK(scope_set_holdoff(0) && scope_set_trig_when(SCOPE_WHEN_GREATER));
    CHECK(scope_set_trig_time(false, SCOPE_TRIG_LOW_NS) && scope_set_trig_time(true, SCOPE_TRIG_UP_NS));

    st = (struct stim){.shape = S_FLAT, .low = -60};
    CHECK(scope_set_trig_kind(SCOPE_TK_TIMEOUT) && scope_set_trig_time(false, 30000000) && reg32(0x16) == 130 * ms);
    uint64_t end = gw_time_ns() + 5000000U;
    while ((fpga_read(0x1A) & 7) != 3 && gw_time_ns() < end) gw_run_clocks(8);
    st = (struct stim){.shape = S_PULSE, .per = 100000000, .width = 50000000, .low = -60, .high = 60};
    st.go = gw_clocks() + 80U * ms;
    uint16_t s = fpga_read(0x19);
    end = gw_time_ns() + 200000000U;
    while (fpga_read(0x19) == s && gw_time_ns() < end) gw_run_us(100);
    CHECK(fpga_read(0x19) != s);
    s = fpga_read(0x22);  // ACQ_PLACE: bit 15, a real trigger
    printf("Auto, timeout 30 ms, the level up 80 ms after the arming: a record after %.1f ms, %s\n",
           (double)(gw_time_ns() - (end - 200000000U)) / 1e6, s & 0x8000 ? "a real trigger" : "Auto's own");
    CHECK(s & 0x8000);
    CHECK(scope_set_trig_time(false, SCOPE_TRIG_LOW_NS) && scope_set_trig_kind(SCOPE_TK_EDGE));
}

// Either: an edge one way only fires it whichever way that is, a runt up or down, and nothing that is no runt; the kinds
// without it go back to rising
static void either(void) {
    const struct stim rises = {.shape = S_RAMP, .width = 10, .low = -60, .high = 60, .skew = 12000};
    struct stim falls = rises;
    falls.low = 60, falls.high = -60;
    for (int e = SCOPE_EDGE_RISE; e <= SCOPE_EDGE_EITHER; e++) {
        CHECK(scope_set_edge((enum scope_edge)e) && (fpga_read(0x30) & 3) == e);
        bool up = single(rises, 300), down = single(falls, 300);
        printf("edge %d: a rise triggers %d, a fall %d\n", e, up, down);
        CHECK(up == (e != SCOPE_EDGE_FALL) && down == (e != SCOPE_EDGE_RISE));
    }
    scope_set_trigger_uv(uv(40));
    CHECK(scope_set_trig_kind(SCOPE_TK_RUNT) && scope_set_trigger2_uv(uv(-20)) && (fpga_read(0x30) & 0x73) == 0x22);
    const struct stim full = {.shape = S_PULSE, .per = 200, .width = 80, .low = -60, .high = 70};
    struct stim up = full, down = full;
    up.high = 10;
    down.low = 70, down.high = 10;
    CHECK(!single(full, 300) && single(up, 300) && single(down, 300));
    static const enum scope_trig_kind none[] = {SCOPE_TK_PULSE, SCOPE_TK_WINDOW, SCOPE_TK_SLOPE, SCOPE_TK_TIMEOUT,
                                                SCOPE_TK_NTH};
    for (unsigned k = 0; k < sizeof none / sizeof none[0]; k++) {
        struct scope_trigger t;
        CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_edge(SCOPE_EDGE_EITHER));
        CHECK(scope_set_trig_kind(none[k]) && !scope_set_edge(SCOPE_EDGE_EITHER) && !scope_can_either());
        scope_trigger(&t);
        CHECK(t.edge == SCOPE_EDGE_RISE && (fpga_read(0x30) & 3) == 0);
    }
    CHECK(scope_set_trigger2_uv(0) && scope_set_trig_kind(SCOPE_TK_EDGE));
    scope_set_trigger_uv(0);
}

// After a step of 100 counts on a settled mean, what is left over it falls through 37 a time constant later: AC's 2^21
// clocks (16.78 ms, 9.5 Hz), LF reject's 2^9 (4.1 us, 38.9 kHz). LF reject by sines of 100 counts too: 71 left at its
// corner, hardly any at 2 kHz, all at 1 MHz
static void corners(void) {
    const int full = 108;  // at the ADC: 100 after its trims
    struct stim step = {.shape = S_RAMP, .width = 1, .low = 0, .high = full, .skew = 2200000};
    CHECK(scope_set_coupling(SCOPE_TC_AC) && (fpga_read(0x30) >> 8) == 21);
    scope_set_trigger_uv(uv(37));
    scope_set_edge(SCOPE_EDGE_FALL);
    bool fired = single(step, 60000);
    double ms = ((double)gw_clocks() - (double)st.go) * 8e-6 - 4000 * 8e-6;  // less the record after the trigger
    printf("AC: a step of 100 counts falls through 37 after %.2f ms: %.2f Hz\n", ms, 1e3 / (2 * M_PI * ms / -log(0.37)));
    CHECK(fired && fabs(ms + 16.777 * log(0.37)) < 0.35);

    CHECK(scope_set_coupling(SCOPE_TC_LFREJ) && (fpga_read(0x30) >> 8) == 9 && (int8_t)fpga_read(0x31) == 37);
    step.skew = 12000;
    CHECK(single(step, 300) && deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
    scope_window(&win);
    int n = 0;
    while (n < (int)win.trig && rec1[(int)win.trig - 1 - n] > 50) n++;
    printf("LF reject: after %d samples: %.1f kHz\n", n, 125e3 / (2 * M_PI * n / -log(0.37)));
    CHECK(n >= 500 && n <= 518 && abs(rec1[(int)win.trig - 1] - 100) <= 1);
    scope_set_edge(SCOPE_EDGE_RISE);
    static const struct {
        int per, level;
        bool fires;
    } sines[] = {{3217, 66, true}, {3217, 76, false}, {62500, 12, false}, {125, 95, true}};
    for (unsigned k = 0; k < sizeof sines / sizeof sines[0]; k++) {
        const struct stim sine = {.shape = S_SINE, .per = sines[k].per, .high = full, .skew = 12000};
        scope_set_trigger_uv(uv(sines[k].level));
        bool got = single(sine, 1500);
        printf("LF reject: 100 counts at %.1f kHz, level %d: triggers %d\n", 125e3 / sines[k].per, sines[k].level, got);
        CHECK(got == sines[k].fires);
    }
    scope_set_trigger_uv(0);
    CHECK(scope_set_coupling(SCOPE_TC_DC) && (fpga_read(0x30) >> 8) == 0);
}

// Noise of 18 counts on an edge falling over 48 us: a rising trigger takes it for rises without noise reject, not with
// it, and still takes the rising one; a swing between the two bands needs it off
static void noise_reject(void) {
    const struct stim falls = {.shape = S_RAMP, .width = 6000, .low = 60, .high = -60, .noise = 9,
                               .skew = 12000};  // past the pre-trigger words
    struct stim rises = falls;
    rises.low = -60, rises.high = 60;
    const struct stim small = {.shape = S_PULSE, .per = 400, .width = 200, .low = -20, .high = 20};
    struct scope_trigger t;
    for (int on = 0; on < 2; on++) {
        CHECK(scope_set_noise_reject(on));
        scope_trigger(&t);
        CHECK(t.nrej == on && fpga_read(0x32) == (on ? 24 : 12));
        bool wrong = single(falls, 300), right = single(rises, 300), swing = single(small, 300);
        scope_set_edge(true);  // the same the other way
        bool wrong_f = single(rises, 300), right_f = single(falls, 300);
        scope_set_edge(false);
        printf("noise reject %s: +-9 counts of noise on the other edge triggers %d %d, on its own %d %d; +-20 counts %d\n",
               on ? "on" : "off", wrong, wrong_f, right, right_f, swing);
        CHECK(wrong == !on && wrong_f == !on && right && right_f && swing == !on);
    }
}

// Noise reject near the ADC's ends: the band goes only as far as the samples do, so a full swing still triggers
static void noise_reject_ends(void) {
    struct stim full = {.shape = S_PULSE, .per = 400, .width = 200, .low = -128, .high = 127};
    for (int one = 0; one < 2; one++) {
        scope_set_display(2, !one);  // CH1 alone clips earlier, by the halves' offset
        full.ilv = one;
        for (int level = -100; level <= 100; level += level == -80 ? 160 : 5) {
            scope_set_trigger_uv(uv(level));
            for (int neg = 0; neg < 2; neg++) {
                scope_set_edge(neg);
                CHECK(scope_set_noise_reject(false));
                bool off = single(full, 100);
                CHECK(scope_set_noise_reject(true));
                unsigned h = fpga_read(0x32);
                bool on = single(full, 100);
                if (one || level % 10 == 0) printf("%d ch, level %d %s: %u counts, triggers %d (off: %d)\n", 2 - one,
                                                   level, neg ? "falling" : "rising", h, on, off);
                CHECK(on == off && h >= 12 && h <= 24);
                CHECK(off || (neg ? level : -level) > 95);  // at 12 counts too the last of the screen can be out of reach
                if (neg ? level < 0 : level > 0) CHECK(h == 24);
            }
        }
    }
    scope_set_edge(false);
    scope_set_display(2, true);
    // Both ways for a pulse, half the band for a runt, whole where there is room
    scope_set_trigger_uv(uv(95));
    CHECK(fpga_read(0x32) == 24 && scope_set_trig_kind(SCOPE_TK_PULSE) && fpga_read(0x32) < 24);
    scope_set_trigger_uv(uv(20));
    CHECK(fpga_read(0x32) == 24 && scope_set_trig_kind(SCOPE_TK_RUNT) && scope_set_trigger2_uv(uv(-10)));
    CHECK(fpga_read(0x32) == 15);
    struct stim runt = {.shape = S_PULSE, .per = 200, .width = 80, .low = -60, .high = 12};
    CHECK(single(runt, 300));
    CHECK(scope_set_trigger2_uv(uv(-40)) && fpga_read(0x32) == 24);
    CHECK(scope_set_trigger2_uv(0) && scope_set_trig_kind(SCOPE_TK_EDGE));
    scope_set_trigger_uv(0);
    CHECK(scope_set_noise_reject(false) && fpga_read(0x32) == 12);
}

int main(void) {
    boot();
    edge_and_pulse();
    two_levels();
    timeout_and_nth();
    holdoff();
    recomputed();
    boundaries();
    conditions();
    negatives();
    roll_kinds();
    auto_wait();
    either();
    corners();
    noise_reject();
    noise_reject_ends();
    gw_close();
    printf("gw_trig: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
