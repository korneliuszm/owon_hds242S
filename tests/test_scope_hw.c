// Host test of the scope backend's choice (scope_hw.c): ours only for ID0 FH, ID1 DS and READY 1, read in that order
// first in scope_init; anything else gets stock's backend and its boot setup. Stock's scope_display and scope_fresh_ms
// against the arithmetic scope_ui.c and zoyi_scpi.c had before they moved into the backend (98750be8). Ours on a fake
// ACQ_STATUS: a Stop during a capture of more than 1 s waits for it without blocking, a second Stop drops it; record
// reads (deepread.c) during it refused without a restart; a mode change stops at once; a Stop in Normal waits for the
// trigger, and after a late trigger for the post-trigger time.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "deepread.h"
#include "scope.h"
#include "scope_hw.h"
#include "timebase.h"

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

static uint16_t ids[3];  // what 00, 04 and 49 answer
static uint8_t reads[4];
static uint32_t nreads, nwrites, first_writes[2], starts;  // starts: ours' CMD_START (10 = 1)
static bool logged_ours;

static uint32_t clock_ms;  // a millisecond a call; a test may jump it
static uint16_t acq_status;  // ours: ACQ_STATUS (1A)
uint32_t board_millis(void) { return clock_ms++; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { logged_ours = logged_ours || strstr(fmt, "FreeHDS gateware") != NULL; }

void fpga_write(uint8_t r, uint16_t v) {
    if (nwrites < 2) first_writes[nwrites] = (uint32_t)r << 16 | v;
    nwrites++;
    starts += ids[2] == 1 && r == 0x10 && v == 1;
}

uint16_t fpga_read(uint8_t r) {
    if (nreads < sizeof reads) reads[nreads] = r;
    nreads++;
    if (ids[2] == 1 && (r == 0x05 || r == 0x1A)) return r == 0x05 ? 1 : acq_status;  // ours: map 1, the capture's state
    return r == 0x00 ? ids[0] : r == 0x04 ? ids[1] : r == 0x49 ? ids[2] : r == 0x3B || r == 0x4E ? 1 : 0;
}

// scope_ui.c's record_view and zoyi_scpi.c's fresh_ms before 98750be8, from scope_window
static bool old_display(struct scope_display *d, float *rate) {
    unsigned tb = scope_timebase_applied();
    *rate = (float)scope_timebase_rate_hz(tb);
    struct scope_window w;
    scope_window(&w);
    if (w.roll || !w.len) return false;
    d->map_len = w.len;
    d->map_trig = w.trig >= 0 ? (int32_t)w.trig : -1;
    if (scope_timebase_ns(tb) >= 100 && w.step >= 1) {
        d->map_start = w.start;
        d->map_span = (int32_t)(w.step * w.columns);
    } else {
        float col = (float)scope_timebase_ns(tb) * 1e-9f / 25.0f * (float)w.rate_hz;  // samples per column
        d->map_start = (int32_t)((float)w.trig - (float)(150 - scope_hoff_shown()) * col);
        d->map_span = (int32_t)(col * 300.0f + 0.5f);
    }
    return true;
}
static uint32_t old_fresh_ms(void) {
    struct scope_window w;
    scope_window(&w);
    if (w.roll || !(w.rate_hz > 0)) return 0;
    float rec_ms = (float)w.len * 1000.0f / (float)w.rate_hz;
    return (uint32_t)(rec_ms * 1.125f) + 5U;
}

// Every timebase, both channel sets, offsets in and past the record, running and stopped
static void stock_display_same(void) {
    static const int32_t hs[] = {0, 37, -120, 2000, -3900};
    unsigned cases = 0, bad = 0;
    for (int two = 0; two < 2; two++) {
        scope_set_display(2, two);
        for (unsigned tb = 0; tb < scope_timebase_count(); tb++) {
            scope_set_timebase(tb);
            for (unsigned k = 0; k < sizeof hs / sizeof hs[0]; k++) {
                for (int run = 1; run >= 0; run--) {
                    scope_run(run);
                    scope_set_hoff(hs[k]);
                    struct scope_display d, o = {0};
                    float rate;
                    scope_display(&d);
                    bool map = old_display(&o, &rate);
                    int32_t h = scope_hoff_shown();
                    bool same = d.trig_x == -h && d.s_per_col == (float)scope_timebase_ns(tb) / 25e9f &&
                                d.rate_hz == rate && (map ? d.map_len == o.map_len && d.map_trig == o.map_trig &&
                                                                d.map_start == o.map_start && d.map_span == o.map_span
                                                          : d.map_len == 0) &&
                                scope_fresh_ms() == old_fresh_ms();
                    bad += !same;
                    cases++;
                }
            }
        }
    }
    scope_run(true);
    printf("stock display: %u cases, %u differ\n", cases, bad);
    CHECK(cases > 500 && bad == 0);
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return !i.running && i.state == SCOPE_STOP && !i.stopping;
}

// Ours, a Single's 64K at 100 ms/div: a capture of over a second writes over the shown record. A Stop during it
// returns at once and waits for it (state READY, as a Single armed shows) however long it runs; a second Stop drops it.
static void long_stop(void) {
    scope_init();
    scope_settled();
    unsigned tb = 0;
    while (tb < scope_timebase_count() && strcmp(scope_timebase_name_of(tb), "100ms") != 0) tb++;
    scope_set_display(2, false);
    CHECK(scope_set_roll(SCOPE_ROLL_OFF) && scope_set_timebase(tb) && scope_depth() == 65536);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    CHECK(scope_fresh_ms() > 1000);
    acq_status = 3;  // armed, then filling: no record yet
    for (int k = 0; k < 10 && !scope_busy_ms(); k++) {  // an attenuator change settles first (100 ms)
        clock_ms += 200;
        scope_poll();
    }
    CHECK(scope_busy_ms() > 1000 && !scope_has_record());
    uint32_t t0 = clock_ms;
    scope_run(false);
    struct scope_info i;
    scope_info(&i);
    printf("ours, Stop during a 64K capture at 100 ms/div: %lu ms in the call, stopping %d\n",
           (unsigned long)(clock_ms - t0), i.stopping);
    CHECK(clock_ms - t0 < 20 && i.running && i.stopping && !scope_pause(true));
    clock_ms += 1500;  // the capture runs on past a second
    for (int k = 0; k < 5; k++) scope_poll();
    scope_info(&i);
    CHECK(i.running && i.stopping && i.state == SCOPE_READY);
    unsigned stops = i.stops;
    acq_status = 0x1D;  // done, ready, triggered: its record
    scope_poll();
    scope_info(&i);
    CHECK(stopped() && scope_has_record() && i.stops == stops + 1 && scope_busy_ms() == 0);
    // Run again: the next capture writes over that record; a second Stop drops it at once, with no record left
    scope_run(true);
    acq_status = 3;
    scope_poll();
    scope_run(false);
    scope_info(&i);
    CHECK(i.running && i.stopping && !scope_has_record());
    t0 = clock_ms;
    scope_run(false);
    uint32_t dt = clock_ms - t0;
    scope_poll();
    CHECK(stopped() && !scope_has_record() && dt < 20);
    // A Stop whose record isn't wanted (another screen) never waits either
    scope_run(true);
    scope_poll();
    t0 = clock_ms;
    scope_stop_now();
    dt = clock_ms - t0;
    scope_poll();
    CHECK(stopped() && dt < 20);
}

// Three record reads 500 ms apart (the decoder's tick), each refused; true if none restarted the capture
static bool three_reads(void) {
    uint32_t s0 = starts;
    int8_t a[64];
    bool refused = true;
    for (int k = 0; k < 3; k++) {
        clock_ms += 500;
        scope_poll();
        refused = refused && deep_read_at(1, a, 0, sizeof a) == -1;
    }
    return refused && starts == s0;
}

// Review of 316c12f7, the same capture: a read refused restarted it (a full setup), so it never completed and a Stop
// waiting for it never ended. A mode change during the wait stops at once (it restarted the run). A Stop waits also
// for a capture past its time, armed (Normal, no trigger: a second Stop drops it) or after a late trigger (review of
// 5bedc87a: both stopped at once; owner, 2026-12-19).
static void long_reads(void) {
    scope_run(true);  // the Single again
    acq_status = 3;
    scope_poll();
    uint32_t busy = scope_busy_ms();
    CHECK(busy > 1000 && three_reads() && scope_busy_ms() < busy - 1000);
    uint32_t s0 = starts;
    acq_status = 0x1D;
    scope_poll();
    CHECK(stopped() && scope_has_record() && scope_busy_ms() == 0 && starts == s0);
    scope_run(true);
    acq_status = 3;  // a Stop waits for that one, through the reads
    scope_poll();
    scope_run(false);
    struct scope_info i;
    scope_info(&i);
    CHECK(i.stopping && three_reads());
    acq_status = 0x1D;
    scope_poll();
    CHECK(stopped() && scope_has_record());
    // Peak chosen while a Stop waits: stopped at once, not running again
    scope_run(true);
    acq_status = 3;
    scope_poll();
    scope_run(false);
    scope_set_acq(SCOPE_ACQ_PEAK);
    scope_poll();
    CHECK(stopped());
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    // Normal, the first capture after the dropped one, armed past its time: the Stop waits, a second drops the capture
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    acq_status = 3;
    scope_poll();
    clock_ms += scope_fresh_ms() + 100;
    CHECK(scope_busy_ms() == UINT32_MAX);
    scope_run(false);
    scope_poll();
    scope_info(&i);
    CHECK(i.running && i.stopping && i.state == SCOPE_READY);
    scope_run(false);
    scope_poll();
    CHECK(stopped() && !scope_has_record());
    // Normal, triggered late (past fresh_ms): the post-trigger time left (half the record at h 0), the Stop waits and
    // ends with the record
    scope_run(true);
    CHECK(scope_set_hoff(0));  // running: a full setup (stopped, the pan's limits)
    acq_status = 3;
    scope_poll();
    clock_ms += scope_fresh_ms() + 100;
    acq_status = 4;  // after the trigger
    scope_poll();
    uint32_t post = scope_busy_ms();
    printf("ours, Normal triggered late: %lu ms left of %lu\n", (unsigned long)post, (unsigned long)scope_fresh_ms());
    CHECK(post > scope_fresh_ms() / 3 && post < scope_fresh_ms() && post != UINT32_MAX);
    scope_run(false);
    scope_poll();
    scope_info(&i);
    CHECK(i.running && i.stopping);
    unsigned stops = i.stops;
    acq_status = 0x1D;
    scope_poll();
    scope_info(&i);
    CHECK(stopped() && scope_has_record() && i.stops == stops + 1);
    // Review of c322ef60: Single armed past its time, a Stop waits; the record arriving then is the Single's (counted,
    // so Save on Single fires), not a plain Stop's
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    acq_status = 3;
    scope_poll();
    clock_ms += scope_fresh_ms() + 100;
    CHECK(scope_busy_ms() == UINT32_MAX);
    scope_run(false);
    scope_poll();
    scope_info(&i);
    CHECK(i.running && i.stopping);
    unsigned singles = i.singles;
    acq_status = 0x1D;
    scope_poll();
    scope_info(&i);
    CHECK(stopped() && scope_has_record() && i.singles == singles + 1);
    // Auto after a Single: its record is past half the ring, so the first capture drops it and a Stop waits; the next
    // ones take the other half, and a Stop keeps the last record at once (the whole memory is half running)
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    acq_status = 3;
    scope_poll();
    CHECK(!scope_has_record() && scope_busy_ms() > 1000);
    acq_status = 0x1D;
    scope_poll();
    clock_ms += 60;
    acq_status = 3;
    scope_poll();
    CHECK(scope_has_record() && scope_busy_ms() == 0);
    struct scope_window w;
    scope_run(false);
    scope_poll();
    scope_window(&w);
    CHECK(stopped() && scope_has_record() && w.len == 32768);
    scope_run(true);
    // The menu's Sweep row (OpenOSC c4a3617f): after a finished Single, Auto or Normal starts at once; the choice of F3 or
    // TRIG:SWE waits for Run, and so does the row's after a plain Stop
    static const enum scope_sweep go[] = {SCOPE_SWEEP_AUTO, SCOPE_SWEEP_NORMAL};
    for (unsigned k = 0; k < 2; k++) {
        scope_set_sweep(SCOPE_SWEEP_SINGLE);
        acq_status = 0x1D;
        scope_poll();
        CHECK(stopped());
        scope_menu_sweep(SCOPE_SWEEP_SINGLE);  // Single itself: the record kept
        scope_info(&i);
        CHECK(!i.running);
        scope_choose_sweep(go[k]);
        scope_info(&i);
        CHECK(!i.running);
        scope_menu_sweep(go[k]);  // the row takes it, already held or not
        scope_info(&i);
        CHECK(i.running);
    }
    scope_stop_now();
    scope_menu_sweep(SCOPE_SWEEP_AUTO);
    scope_info(&i);
    CHECK(!i.running);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
}

static unsigned tb_named(const char *name) {
    unsigned tb = 0;
    while (tb < scope_timebase_count() && strcmp(scope_timebase_name_of(tb), name) != 0) tb++;
    return tb;
}

// A Stop that finds the capture complete and stopped, the capture's record kept
static bool stop_waits_for_record(void) {
    struct scope_info i;
    scope_run(false);
    scope_poll();
    scope_info(&i);
    bool waited = i.running && i.stopping;
    acq_status = 0x1D;
    scope_poll();
    return waited && stopped() && scope_has_record();
}

// Review of c322ef60: with no record a short capture counted as not over, so a Stop stopped at once and kept none:
// a restart after a long capture had dropped the record, and the first capture after a kind change out of roll
static void no_record_waits(void) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    acq_status = 3;
    scope_poll();
    CHECK(!scope_has_record());
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // a restart at half the ring: the record is already gone
    scope_poll();
    CHECK(!scope_has_record() && scope_busy_ms() > 0 && stop_waits_for_record());
    scope_run(true);
    CHECK(scope_set_roll(SCOPE_ROLL_AUTO) && scope_set_timebase(tb_named("100ms")));  // Edge rolls
    acq_status = 3;
    scope_poll();
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE));  // triggered records: roll's ring is no record of theirs
    scope_poll();
    CHECK(!scope_has_record() && scope_busy_ms() > 0 && stop_waits_for_record());
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_roll(SCOPE_ROLL_OFF) && scope_set_timebase(tb_named("10ms")));
}

// The whole record memory, 8000 values in high resolution (owner, 2026-12-19), at every timebase, format, channel
// count, running and Single: at least 16
// divisions, the fastest whole divider that gives them, never above 250 MS/s (125 with two channels). `table` as an
// argument prints docs/gateware-firmware.md's table.
static bool print_table;
static void rate_table(void) {
    static const char *const names[] = {"Sample", "Peak", "Hi-res"};
    static const uint32_t full[3][2][2] = {  // one channel and two, running and Single
        {{32768, 65536}, {16384, 32768}}, {{32768, 65536}, {16384, 32768}}, {{8000, 8000}, {8000, 8000}}};
    scope_set_roll(SCOPE_ROLL_OFF);
    scope_set_hoff(0);
    unsigned cases = 0, bad = 0;
    for (unsigned tb = 0; tb < scope_timebase_count(); tb++) {
        double s_div = (double)scope_timebase_ns(tb) * 1e-9;
        if (print_table) printf("| %s |", scope_timebase_name_of(tb));
        for (int acq = 0; acq < 3; acq++) {
            CHECK(scope_set_acq((enum scope_acq)acq));
            for (int two = 0; two < 2; two++) {
                scope_set_display(2, two);
                for (int one_shot = 0; one_shot < 2; one_shot++) {
                    scope_set_sweep(one_shot ? SCOPE_SWEEP_SINGLE : SCOPE_SWEEP_AUTO);
                    scope_set_timebase(tb);
                    struct scope_window w;
                    acq_status = 0x1D;
                    scope_poll();  // the record is in
                    acq_status = 3;
                    scope_window(&w);
                    bool kept = acq == 0 || scope_timebase_ns(tb) >= 10000;  // peak and sums: from 10 us/div
                    uint32_t len = full[kept ? acq : 0][two][one_shot];
                    double most = kept && acq ? 62.5e6 / (acq == 2 && two ? 2 : 1) : two ? 125e6 : 250e6;
                    double per = 125e6 / (kept && acq == 2 && two ? 2 : 1), span = (double)w.len / w.rate_hz / s_div;
                    double div = per / w.rate_hz, faster = w.rate_hz == 125e6 && !two ? 250e6 : per / (div - 1);
                    bool ok = w.len == len && span >= 15.9999 && w.rate_hz <= most * 1.000001 &&
                              (div < 1 || fabs(div - round(div)) < 1e-6 * div) &&
                              w.rate_hz == scope_timebase_rate_hz(tb) &&  // the next divider doesn't give the 16:
                              (w.rate_hz >= most * 0.999999 || (double)len / faster / s_div < 16.0);
                    ok = ok && w.len / w.rate_hz >= 8000.0 / 500 * s_div * 0.9999 && w.trig > len / 2 - 2.0 &&
                         w.trig < len / 2 + 2.0;
                    // and never slower than the timebase's own rate, stock's; high resolution averages instead
                    ok = ok && ((kept && acq == 2) || w.rate_hz >= timebase_rate(tb, !two) * 0.9999);
                    if (!ok) printf("%s, %s, %d channels, %s: %u values at %.6g, %.2f divisions\n",
                                    scope_timebase_name_of(tb), names[acq], two + 1, one_shot ? "Single" : "running",
                                    (unsigned)w.len, w.rate_hz, span);
                    bad += !ok;
                    cases++;
                    if (print_table) printf(" %.4g, %.1f |", w.rate_hz / 1e6, span);
                }
            }
        }
        if (print_table) printf("\n");
    }
    printf("whole memory: %u cases, %u wrong\n", cases, bad);
    CHECK(cases == 29 * 12 && bad == 0);
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_display(2, false);
}

// A save's 8000 of a longer record: they cover the screen, wherever it is panned, and lie in the record
static void cuts(void) {
    unsigned bad = 0, cases = 0;
    static const int32_t hs[] = {0, 100, -150};
    for (unsigned tb = 0; tb < scope_timebase_count(); tb++) {
        for (int one_shot = 0; one_shot < 2; one_shot++) {
            for (unsigned k = 0; k < 3; k++) {
                for (int peak = 0; peak < 2; peak++) {
                    scope_set_sweep(one_shot ? SCOPE_SWEEP_SINGLE : SCOPE_SWEEP_AUTO);
                    scope_set_peak(peak);
                    scope_set_timebase(tb);
                    scope_set_hoff(hs[k]);
                    acq_status = 0x1D;
                    scope_poll();
                    acq_status = 3;
                    struct scope_window w;
                    struct scope_display d;
                    struct deep_cut c;
                    scope_window(&w);
                    scope_display(&d);
                    deep_cut_shown(&c, DEEP_LEN);
                    bad += c.peak != w.peak || w.peak != (peak && tb >= 10);  // 5 us/div: plain samples
                    int64_t a = d.map_start < 0 ? 0 : d.map_start, e = (int64_t)d.map_start + d.map_span;
                    e = e > w.len ? w.len : e;
                    uint32_t end = c.first + c.n * c.stride;
                    bad += c.n > DEEP_LEN || c.n < 5000 || end > w.len || (c.peak && (c.n & 1U)) || (c.first & 1U) ||
                           (int64_t)c.first > a + 2 || (int64_t)end + 2 * (int64_t)c.stride < e;
                    cases++;
                }
            }
        }
    }
    printf("cuts: %u cases, %u wrong\n", cases, bad);
    CHECK(bad == 0);
    // Saved after the menu went to Sample while stopped: the record is still pairs
    scope_set_peak(true);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(13);
    acq_status = 0x1D;
    scope_poll();
    acq_status = 3;
    scope_poll();
    scope_run(false);
    scope_set_peak(false);
    struct deep_cut c;
    deep_cut_shown(&c, DEEP_LEN);
    CHECK(!scope_peak() && c.peak);
    scope_run(true);
    scope_set_hoff(0);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
}

int main(int argc, char **argv) {
    print_table = argc > 1 && strcmp(argv[1], "table") == 0;
    static const uint16_t others[][3] = {{0, 0, 1}, {0xFFFF, 0xFFFF, 0xFFFF}, {0x4453, 0x4648, 1}, {0x4648, 0, 1},
                                         {0, 0x4453, 1}, {0x4648, 0x4454, 1}, {0x4649, 0x4453, 1},
                                         {0x4648, 0x4648, 1}, {0x4648, 0x4453, 0}, {0x4648, 0x4453, 0x4453}};
    CHECK(scope_hw_ours(0x4648, 0x4453, 1));
    for (unsigned i = 0; i < sizeof others / sizeof others[0]; i++) {
        CHECK(!scope_hw_ours(others[i][0], others[i][1], others[i][2]));
    }
    CHECK(scope_hw == &scope_hw_stock);  // before the choice too: calls before scope_init

    ids[0] = 0x4648;  // our IDs but READY 0: stock's boot
    ids[1] = 0x4453;
    scope_init();
    CHECK(nreads >= 3 && reads[0] == 0x00 && reads[1] == 0x04 && reads[2] == 0x49);
    CHECK(scope_hw == &scope_hw_stock && !logged_ours);
    struct scope_window w;
    memset(&w, 0x55, sizeof w);
    scope_window(&w);
    CHECK(w.col_s == 0 && w.trig_col == 0);  // WAV:VIEW? keeps its own time axis under stock
    uint32_t n;
    scope_trace(&n);
    CHECK(n == 220 && nwrites == 220 && first_writes[0] == 0xB80001 && first_writes[1] == 0xF80001);
    stock_display_same();
    // what only ours offers is refused under stock's: high resolution, record lengths other than 8000
    CHECK(!scope_can_hires() && !scope_set_acq(SCOPE_ACQ_HRES) && scope_acq() == SCOPE_ACQ_SAMPLE);
    CHECK(!scope_can_depth() && !scope_set_depth(65536) && scope_set_depth(8000) && scope_depth_max() == 8000);
    CHECK(scope_set_acq(SCOPE_ACQ_PEAK) && scope_peak() && scope_set_acq(SCOPE_ACQ_SAMPLE));

    ids[2] = 1;  // all three: ours (its boot on the model: test_gw_scope.c)
    nreads = 0;
    scope_hw_choose();
    CHECK(nreads == 3 && reads[0] == 0x00 && reads[1] == 0x04 && reads[2] == 0x49);
    CHECK(scope_hw == &scope_hw_fh && logged_ours);
    CHECK(scope_can_hires() && scope_can_depth() && scope_depth_max() == 65536);
    long_stop();
    long_reads();
    no_record_waits();

    rate_table();
    cuts();

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
