// scope.c and scope_hw_fh.c through scope.h on our gateware's Verilated core (gw_model.h): boot, every range's pins,
// captures of known ADC streams, Single, the screen readout, the traces on the panel, positions past the record (the
// trigger delay), positions within it, CH2 as the source, two-channel peak, a 5 ns/div period on the panel, roll, the
// attenuator's timing, a boot at 500 mV/div through main.c's order, records completed between polls, and another map's
// gateware left alone. Milliseconds are the MCU's: front_end, boot_500mv, unseen and readout run on the quick model (gw_model.h);
// the attenuators' rest of the design as built is checked in test_gw_harness.c.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "gw_memo.h"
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

static uint16_t att_writes[16];
static unsigned n_att, n_writes, n_words;  // n_words: of the record, read by the MCU
static bool other_map;  // VERSION reads as the next map's
static bool older;      // FEATURES reads without REPEAT, as from an image before it: its bits are then never written

uint16_t fpga_read(uint8_t index) {
    uint16_t v = gw_read(index);
    n_words += index == 0x71;
    if (index == 0x05 && other_map) v++;
    if (index == 0x0F && older) v &= 3;
    return v;
}
void fpga_write(uint8_t index, uint16_t value) {
    if (index == 0x60 && n_att < 16) att_writes[n_att++] = value;
    n_writes++;
    if (older && (index == 0x11 || index == 0xD0)) CHECK(!(value & 0x80));
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---- the ADC's streams: per channel a sine (or nothing), interleaved B half a clock late ----

static struct sig {
    double period, amp, phase;  // clocks; counts
    bool on;
} sig[2];

// Whole periods, t taken modulo one: the stream and the search below compute each value alike
static int8_t sample_at(int k, double t) {
    double v = sig[k].amp * sin(2 * M_PI * (fmod(t, sig[k].period) + sig[k].phase) / sig[k].period);
    return (int8_t)lround(v);
}
static int8_t sample(int k, double t) {
    static struct gw_memo memo[2];
    return sig[k].on ? gw_memo_at(&memo[k], sig[k].period, sig[k].amp, sig[k].phase, 0, sample_at, k, t) : 0;
}

// Half B: CH2, or CH1 half a clock later (interleaved; ignored with one channel at a divider)
static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double t = (double)clock;
    s->a_rise = (uint8_t)sample(0, t);
    s->b_rise = (uint8_t)(sig[1].on ? sample(1, t) : sample(0, t + 0.5));
    s->a_fall = s->a_rise;
    s->b_fall = s->b_rise;
}

// vertical_half.v: plus the offset, clipped, times the trim / 1024 rounded down, within 8 bits
static int scaled(int in, int off, int clip, int trim) {
    int s = in + off;
    s = s > clip ? clip : s < -clip ? -clip : s;
    int v = (s * trim) >> 10;
    return v > 127 ? 127 : v < -128 ? -128 : v;
}

struct vert {
    int trim_a, trim_b, off_b, clip_a, clip_b;
};
static void vert_now(struct vert *v) {
    v->trim_a = (int16_t)fpga_read(0x64);
    v->trim_b = (int16_t)fpga_read(0x65);
    v->off_b = (int8_t)(fpga_read(0x66) >> 8);
    v->clip_a = fpga_read(0x67) & 0xFF;
    v->clip_b = fpga_read(0x67) >> 8;
}

// ---- helpers ----

static void poll_until(bool (*done)(void), uint32_t limit_ms) {
    uint64_t end = gw_time_ns() + (uint64_t)limit_ms * gw_ms_ns();
    while (!done() && gw_time_ns() < end) scope_poll();
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;  // the state alone reads STOP before the first poll
}

static bool idle_att(void) { return (fpga_read(0x60) & 0x100) == 0; }
static bool armed(void) { return (fpga_read(0x1A) & 7) == 3; }
static bool capturing(void) { return (fpga_read(0x1A) & 7) == 3 || (fpga_read(0x1A) & 7) == 4; }

static uint64_t t_change[4];
static unsigned changes;
static uint8_t att_pins;
static void watch_att(void) {
    struct gw_pins p;
    gw_get_pins(&p);
    if (p.fe_att != att_pins && changes < 4) t_change[changes++] = gw_time_ns();
    att_pins = p.fe_att;
}

// ADC_CLOCK and the routing pins: bit 1 (G3) with CH1 alone, none with both channels
static bool route_is(uint16_t clock, uint8_t pins) {
    struct gw_pins p;
    gw_get_pins(&p);
    return fpga_read(0x50) == clock && p.adc_route == pins;
}

static int8_t rec1[DEEP_LEN], rec2[DEEP_LEN];

static double interp(const int8_t *r, double t) {
    int a = (int)floor(t);
    if (a < 0 || a + 1 >= (int)DEEP_LEN) return 1e9;
    return r[a] + (r[a + 1] - r[a]) * (t - a);
}

// The record against the scaled stream: the clock of value 0 found by search, then every value equal. *clocks a value
// (interleaved: 0.5, its halves alternating). Returns the values that differ.
static unsigned match(const int8_t *r, int k, double per_value, bool ilv, const struct vert *v, double *t0) {
    unsigned best = DEEP_LEN + 1;
    for (double o = 0; o < sig[k].period && best; o += 0.5) {
        unsigned bad = 0;
        for (unsigned i = 0; i < DEEP_LEN && bad < best; i++) {
            double t = o + i * per_value;
            bool half_b = ilv ? (i & 1) : k == 1;
            int in = sample(k, t);
            int want = half_b ? scaled(in, v->off_b, v->clip_b, v->trim_b) : scaled(in, 0, v->clip_a, v->trim_a);
            bad += r[i] != want;
        }
        if (bad < best) {
            best = bad;
            *t0 = o;
        }
    }
    return best;
}

static int level_now(void) { return (int8_t)(fpga_read(0x31) & 0xFF); }

// CH1's scaled stream at clock t (interleaved, a half clock on: half B)
static double stream_at(double t, bool ilv, const struct vert *v) {
    bool half_b = ilv && fmod(t, 1.0) != 0.0;
    int in = sample(0, t);
    return half_b ? scaled(in, v->off_b, v->clip_b, v->trim_b) : scaled(in, 0, v->clip_a, v->trim_a);
}

// The trigger where the record says it is (value 0 at clock t0), on the stream itself: it holds outside the record too.
// Between the sample at or after it and the one before.
static bool stream_trigger(double t0, double per_value, bool ilv, const struct vert *v, double trig, bool falling) {
    double t = t0 + trig * per_value, dt = ilv ? 0.5 : 1.0, b = ceil(t / dt) * dt, a = b - dt;
    double x0 = stream_at(a, ilv, v), x1 = stream_at(b, ilv, v), at = x0 + (x1 - x0) * (t - a) / dt;
    printf("  the stream at the trigger (clock %.2f): %.1f, level %d, slope %.0f\n", t, at, level_now(), x1 - x0);
    return fabs(at - level_now()) <= 1.5 && (falling ? x1 < x0 : x1 > x0);
}

// The panel's CH1 against the record: in every column within the record's values there, pen included; column 299's
// centre is the border's x 311. Columns past the record are skipped. Returns the columns checked; *bad those without
// the trace or with pixels astray.
static unsigned panel_check(const int8_t *rec, double per_col, double start, unsigned *bad) {
    const uint16_t *px = gw_panel_frame();
    unsigned n = 0;
    *bad = 0;
    for (unsigned c = 0; c < 299; c++) {
        int mx = -200, mn = 200;
        // the pen is 3 pixels: the columns either side reach in
        int k0 = (int)ceil(start + (c - 1.0) * per_col) - 1, k1 = (int)floor(start + (c + 2.0) * per_col) + 1;
        if (k0 < 0 || k1 >= (int)DEEP_LEN) continue;
        for (int k = k0; k <= k1; k++) {
            mx = rec[k] > mx ? rec[k] : mx;
            mn = rec[k] < mn ? rec[k] : mn;
        }
        bool seen = false, stray = false;
        for (int y = 20; y < 220; y++) {
            if (px[y * 320 + 12 + c] != 0xF800) continue;
            bool in = y >= 119 - mx - 2 && y <= 119 - mn + 2;
            seen = seen || in;
            stray = stray || (!in && (y > 119 - mn + 4 || y < 119 - mx - 4));
        }
        n++;
        *bad += !seen || stray;

    }
    return n;
}

// Until the record's own pass is on the panel
static void wait_drawn(void) {
    scope_poll();
    uint32_t f0 = gw_panel_frames();
    uint64_t end = gw_time_ns() + 500000000U;  // bounded: a fault fails the check below rather than hanging
    while ((!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 2) && gw_time_ns() < end) gw_run_us(200);
    CHECK(gw_time_ns() < end);
}

// A Single capture of the stream; the record read back of channel ch and its trigger checked: the record crosses the
// level there, on the edge asked for, and so does the stream; the trigger at value want_trig
static void single_capture(bool falling, double per_value, bool ilv, const char *what, double want_trig) {
    scope_set_edge(falling);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    if (getenv("GW_DEBUG")) {
        for (int k = 0; k < 20; k++) {
            uint64_t e = gw_time_ns() + 500000;
            while (gw_time_ns() < e) scope_poll();
            printf("dbg %.1f ms: status %04X live %04X mode %04X pre %u post %u div %u trg %04X lvl %d ctrl %04X\n",
                   gw_time_ns() / 1e6, fpga_read(0x1A), fpga_read(0x52), fpga_read(0x11), fpga_read(0x14),
                   fpga_read(0x15), fpga_read(0x12), fpga_read(0x30), level_now(), fpga_read(0xD0));
        }
    }
    poll_until(stopped, 50);
    struct scope_info i;
    scope_info(&i);
    CHECK(i.state == SCOPE_STOP && !i.running);
    struct vert v;
    vert_now(&v);
    struct scope_window w;
    scope_window(&w);
    CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
    double t0 = 0;
    unsigned bad = match(rec1, 0, per_value, ilv, &v, &t0);
    int lev = level_now();
    bool inside = w.trig >= 1 && w.trig < DEEP_LEN - 2;
    double at = inside ? interp(rec1, w.trig) : lev, slope = interp(rec1, w.trig + 1) - interp(rec1, w.trig - 1);
    printf("%s: %u of %u values differ, trigger at %.2f (pre %lu), record there %.1f, level %d, slope %.1f\n",
           what, bad, DEEP_LEN, w.trig, (unsigned long)w.pre, at, lev, inside ? slope : 0.0);
    if (bad && getenv("GW_DEBUG")) {
        unsigned shown = 0;
        for (unsigned i = 0; i < DEEP_LEN && shown < 12; i++) {
            double t = t0 + i * per_value;
            int want = scaled(sample(0, t), 0, v.clip_a, v.trim_a);
            if (rec1[i] != want) {
                printf("  [%u] %d want %d (in %d)\n", i, rec1[i], want, sample(0, t));
                shown++;
            }
        }
    }
    CHECK(bad == 0);
    CHECK(!inside || (fabs(at - lev) <= 2.5 && (falling ? slope < 0 : slope > 0)));
    CHECK(stream_trigger(t0, per_value, ilv, &v, w.trig, falling));
    CHECK(fabs(w.trig - want_trig) < 4);
}

// ---- tests ----

// main.c's order: scope_init at the compiled defaults (CH1 1 V/div, CH2 100 mV), then settings_init's stored ranges
// (CH1 range, CH2 200 mV), then scope_settled. The attenuator lines (low after configuration) hold until then.
static void boot(int range) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    fpga_write(0x0C, 0x5A01);        // the generator's group opened as gen.c would: init keeps it
    fpga_write(0x0D, 0x10);
    sc.ch1.range = 6, sc.ch1.uv = 1000000;
    sc.ch2.range = 3, sc.ch2.uv = 100000;
    n_att = 0;
    scope_init();
    // A set length: the timebases' own rates, which this test computes with. It plans a format: other_version has none
    if (!other_map) scope_set_depth(8000);
    CHECK(scope_hw == &scope_hw_fh);
    CHECK(n_att == 0);  // the defaults move nothing
    scope_set_range_ch(1, range);
    scope_set_range_ch(2, 4);
    CHECK(n_att == 0);
    scope_settled();
    if (other_map) return;
    CHECK(fpga_read(0x0C) == 1 && fpga_read(0x0D) == 0x1E);
    CHECK(fpga_read(0x60) == (range >= 5 ? 0x100 : 0));  // 500 mV and up: lines to move
    struct scope_channel c2;
    scope_channel(2, &c2);  // on in the later boots
    CHECK(fpga_read(0x53) == 3 && (c2.on ? route_is(9, 0) : route_is(0x29, 2)));  // CH1 alone: to both halves
    CHECK(n_att == (range >= 5) && (range < 5 || att_writes[0] == 0x101));  // only where stored and lines differ
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    // The MCU's layer clear (pixel value 0): the traces below show; palette as the UI sets it
    fpga_write(0x02, 1);
    for (unsigned k = 0; k < 19200; k++) fpga_write(0x01, 0);
    fpga_write(0x02, 0);
    fpga_write(0xC2, 0xF800);  // CH1
    fpga_write(0xC3, 0x07E0);  // CH2
    fpga_write(0xC7, 0x001F);
    fpga_write(0xCD, 0x0841);
}

static void signals(void) {  // what every part but the extra boots begins with
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 13, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    gw_adc_source(adc, NULL);
    scope_set_trigger_uv(162000);  // 20 counts at 200 mV/div
    CHECK(level_now() == 20);
}

static void captures(void) {
    // Two channels at 5 us/div (125 MS/s, a value a clock); both records against their streams
    scope_set_display(2, true);
    scope_set_timebase(9);
    single_capture(false, 1, false, "two channels, 5 us, rising", DEEP_LEN / 2.0);
    CHECK(route_is(9, 0));
    struct vert v;
    vert_now(&v);
    double t0;
    CHECK(deep_read(2, rec2, DEEP_LEN) == (int)DEEP_LEN);
    CHECK(match(rec2, 1, 1, false, &v, &t0) == 0);
    // Single stops after one: polls go on, the record and the gateware's state stay
    uint16_t st = fpga_read(0x1A);
    for (int k = 0; k < 2000; k++) scope_poll();
    struct scope_info i;
    scope_info(&i);
    CHECK((st & 0xF) == 0xD && fpga_read(0x1A) == st && i.singles == 1 && i.state == SCOPE_STOP);

    // The screen readout: 300 (max, min) pairs over the trace view, the trigger at column 148 (x 160)
    int8_t scr[SCOPE_SCREEN_POINTS];
    CHECK(scope_read_screen(1, scr, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);
    bool pairs = true;
    for (unsigned c = 0; c < 300; c++) pairs = pairs && scr[2 * c] >= scr[2 * c + 1];
    CHECK(pairs && scr[2 * 148] >= level_now() - 3 && scr[2 * 148 + 1] <= level_now() + 3);

    // The traces drawn by the FPGA from the record: CH1's colour in every column, within its values there
    wait_drawn();
    const uint16_t *px = gw_panel_frame();
    struct scope_window w;
    scope_window(&w);
    unsigned wrong, cols = panel_check(rec1, 25, w.trig - 148.5 * 25, &wrong);  // 5 us/div: 25 values a column
    printf("traces: CH1 checked in %u of 300 columns, %u wrong\n", cols, wrong);
    if (getenv("GW_PPM")) {
        FILE *f = fopen(getenv("GW_PPM"), "wb");
        fprintf(f, "P6 320 240 255\n");
        for (unsigned k = 0; k < 320 * 240; k++) {
            unsigned char rgb[3] = {(unsigned char)((px[k] >> 11) << 3), (unsigned char)(((px[k] >> 5) & 63) << 2),
                                    (unsigned char)((px[k] & 31) << 3)};
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
    CHECK(cols == 299 && wrong == 0);
    unsigned ch2 = 0;
    for (unsigned k = 0; k < 320 * 240; k++) ch2 += px[k] == 0x07E0;
    CHECK(ch2 > 300);

    // One channel at 10 us/div (DIV 2, two samples a word), falling; both counters at CH1's level
    scope_set_display(2, false);
    CHECK(fpga_read(0x97) == 0x1414);
    scope_set_timebase(10);
    single_capture(true, 2, false, "one channel, 10 us, falling", DEEP_LEN / 2.0);
    CHECK(route_is(0x29, 2));
    CHECK(deep_read(2, rec2, 10) == 10 && rec2[0] == 0 && rec2[9] == 0);  // no CH2 in a one-channel record

    // Interleaved at 2 us/div: 250 MS/s, half B a half clock later with its own trim and offset
    sig[1].on = false;
    scope_set_timebase(8);
    single_capture(false, 0.5, true, "interleaved, 2 us, rising", DEEP_LEN / 2.0);
    CHECK(route_is(0x23, 2));

    // Normal: triggered once a record by a real trigger is in
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    uint32_t until = board_millis() + 30;
    while (board_millis() < until) scope_poll();
    scope_info(&i);
    CHECK(i.state == SCOPE_TRIG && i.running);

    // Peak at 20 us/div (DIV 5): (max, min) pairs, each over two sample windows
    scope_set_timebase(11);
    scope_set_peak(true);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(stopped, 50);
    CHECK(fpga_read(0x11) == 0x05);
    CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
    vert_now(&v);
    int top = scaled(100, 0, v.clip_a, v.trim_a), bottom = scaled(-100, 0, v.clip_a, v.trim_a), hi = -200, lo = 200;
    bool ordered = true;
    for (unsigned k = 0; k < DEEP_LEN; k += 2) {
        ordered = ordered && rec1[k] >= rec1[k + 1];
        hi = rec1[k] > hi ? rec1[k] : hi;
        lo = rec1[k + 1] < lo ? rec1[k + 1] : lo;
    }
    CHECK(ordered && hi == top && lo == bottom);
    scope_set_peak(false);

    // Force: Single with no signal completes at once, by no real trigger
    sig[0].on = sig[1].on = false;
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(armed, 5);
    CHECK(!stopped() && armed());  // waiting
    CHECK(scope_force_trigger());
    poll_until(stopped, 10);
    CHECK(stopped() && (fpga_read(0x1A) & 0x18) == 0x08);

    // The flat record's measurements once its pass shows (test_gw_meas has the rest); Auto Setup allowed since step 5
    wait_drawn();
    struct scope_meas m;
    scope_measure(1, &m);
    CHECK(m.on && m.max == 0 && m.min == 0 && m.periods == 0 && m.rate_hz > 0);
    CHECK(scope_can_autoset() && scope_can_selfcal());
}

// Peak with both channels: two words a window, (max, min) of each channel's own stream; the screen readout of CH2 too
static void peak_two(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 13, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    scope_set_display(2, true);
    scope_set_source(1);
    scope_set_timebase(11);
    scope_set_peak(true);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(stopped, 50);
    CHECK(stopped() && (fpga_read(0x11) & 0x04));
    struct vert v;
    vert_now(&v);
    int8_t *recs[2] = {rec1, rec2};
    for (int k = 0; k < 2; k++) {
        CHECK(deep_read(k + 1, recs[k], DEEP_LEN) == (int)DEEP_LEN);
        int amp = (int)sig[k].amp;
        int top = k ? scaled(amp, v.off_b, v.clip_b, v.trim_b) : scaled(amp, 0, v.clip_a, v.trim_a);
        int bottom = k ? scaled(-amp, v.off_b, v.clip_b, v.trim_b) : scaled(-amp, 0, v.clip_a, v.trim_a);
        int hi = -200, lo = 200;
        bool ordered = true;
        for (unsigned i = 0; i < DEEP_LEN; i += 2) {
            ordered = ordered && recs[k][i] >= recs[k][i + 1];
            hi = recs[k][i] > hi ? recs[k][i] : hi;
            lo = recs[k][i + 1] < lo ? recs[k][i + 1] : lo;
        }
        printf("peak, two channels: CH%d %d..%d (stream %d..%d)%s\n", k + 1, lo, hi, bottom, top,
               ordered ? "" : ", pairs out of order");
        CHECK(ordered && hi == top && lo == bottom);
        int8_t scr[SCOPE_SCREEN_POINTS];
        CHECK(scope_read_screen(k + 1, scr, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);
        int shi = -200, slo = 200;
        for (unsigned c = 0; c < 300; c++) {
            shi = scr[2 * c] > shi ? scr[2 * c] : shi;
            slo = scr[2 * c + 1] < slo ? scr[2 * c + 1] : slo;
        }
        CHECK(shi == top && slo == bottom);
    }
    scope_set_peak(false);
}

// CH2 as the source: the gateware takes half B's edges; CH2's record crosses the level at the trigger, CH1's need not
static void ch2_source(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 13, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .phase = 7, .on = true};
    scope_set_display(2, true);
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // running: positions are set only then
    scope_set_pos(2, 0);  // the position is analog: the model's stream stays put, the level would not
    CHECK(scope_set_source(2));
    scope_set_trigger_uv(-81000);  // -10 counts at 200 mV/div
    scope_set_edge(true);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(stopped, 50);
    CHECK(stopped() && (fpga_read(0x30) & 4));
    struct vert v;
    vert_now(&v);
    struct scope_window w;
    scope_window(&w);
    CHECK(deep_read(2, rec2, DEEP_LEN) == (int)DEEP_LEN);
    double t0;
    CHECK(match(rec2, 1, 1, false, &v, &t0) == 0);
    double at = interp(rec2, w.trig), slope = interp(rec2, w.trig + 1) - interp(rec2, w.trig - 1);
    printf("CH2 source: trigger at %.2f, CH2 there %.1f, level %d, slope %.1f\n", w.trig, at, level_now(), slope);
    CHECK(level_now() == -10 && fabs(at - level_now()) <= 2.5 && slope < 0 && fabs(w.trig - DEEP_LEN / 2.0) < 4);
    CHECK(fpga_read(0x97) == 0xF614);  // the counters' levels: CH2's -10 on lane B, CH1's 20 on lane A
    scope_set_edge(false);
    CHECK(scope_set_source(1));
    scope_set_trigger_uv(162000);
}

// Polls for ms: Normal on the sine takes records all the while
static void poll_ms(uint32_t ms) {
    uint64_t end = gw_time_ns() + (uint64_t)ms * gw_ms_ns();
    while (gw_time_ns() < end) scope_poll();
}

// Until a capture under way completes, with no poll: the gateware then shows a record the firmware hasn't seen
static void unseen_ready(void) {
    poll_until(armed, 20);
    uint64_t end = gw_time_ns() + 20000000U;
    uint16_t n = fpga_read(0x19);  // READY is clear again in the next capture where they follow by themselves
    while (!(fpga_read(0x1A) & 8) && fpga_read(0x19) == n && gw_time_ns() < end) gw_run_us(20);
    CHECK((fpga_read(0x1A) & 8) || fpga_read(0x19) != n);
}

static bool taken(void) { return !capturing(); }
static void next_capture(void) {  // a record of the setup taken and drawn, the capture after it begun
    poll_until(armed, 1000);
    poll_until(taken, 1000);
    poll_until(armed, 1000);
}

// The screen readout where the MCU starts each capture (5 ms/div, an older image 1 ms): the shown record's points as its
// pass left them, in the next capture or right after a record, never the record read for them (some 50 ms then)
static void readout(void) {
    const unsigned slow = older ? 1 : 5;
    sig[0] = (struct sig){.period = 450000 * slow, .amp = 80, .phase = 13, .on = true};  // 3.6 or 18 ms
    sig[1].on = false;
    gw_adc_source(adc, NULL);
    scope_set_display(2, false);
    scope_set_trigger_uv(162000);
    CHECK(scope_set_depth(65536));
    scope_set_timebase(older ? 16 : 18);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    int8_t a[SCOPE_SCREEN_POINTS], b[SCOPE_SCREEN_POINTS];
    const int n = SCOPE_SCREEN_POINTS;
    for (unsigned k = 0; k < 4; k++) {
        scope_run(true);
        next_capture();
        CHECK(!(fpga_read(0x11) & 0x80));
        if (k < 2) poll_ms(k * 20 * slow);  // in the capture, before and after its trigger
        else gw_run_us(25000 * slow);       // past its end, not polled: the readout takes the new record, waits for its pass
        CHECK(((fpga_read(0x1A) & 8) != 0) == (k >= 2));
        unsigned words = n_words;
        uint64_t t = gw_time_ns();
        CHECK(scope_read_screen(1, a, (unsigned)n) == n);
        printf("readout %u: %.1f ms, %u words of the record\n", k, (double)(gw_time_ns() - t) / gw_ms_ns(), n_words - words);
        CHECK(n_words == words && gw_time_ns() - t < 34ULL * gw_ms_ns());
        scope_run(false);  // the shown record stays: drawn again, the same
        poll_ms(40);
        CHECK(scope_read_screen(1, b, (unsigned)n) == n && !memcmp(a, b, sizeof a) && b[0] != b[200]);
    }
    // Moved while a capture runs: not the pass from before the move
    scope_run(true);
    next_capture();
    CHECK(scope_read_screen(1, a, (unsigned)n) == n && scope_set_hoff(20) && scope_read_screen(1, b, (unsigned)n) == n);
    unsigned off = 0;
    for (int i = 0; i < n - 40; i++) off += abs(b[i] - a[i + 40]) > 1;
    CHECK(off == 0);
    scope_set_hoff(0);
    scope_set_depth(8000);
}

// CH1 read back after a stop against the stream: values and the trigger's place
static void stopped_record(const char *what, double per_value, bool ilv) {
    struct vert v;
    vert_now(&v);
    struct scope_window w;
    scope_window(&w);
    CHECK(deep_read(1, rec1, DEEP_LEN) == (int)DEEP_LEN);
    double t0 = 0;
    unsigned bad = match(rec1, 0, per_value, ilv, &v, &t0);
    printf("%s: %u of %u values differ, trigger at %.2f\n", what, bad, DEEP_LEN, w.trig);
    CHECK(bad == 0 && stream_trigger(t0, per_value, ilv, &v, w.trig, false));
}

// A record completed between polls, then a stop, a new setup or an attenuator change: the firmware takes that record
// (format and trigger) before dropping the capture, as the gateware now shows it. Each case changes the format first.
static void unseen(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 13, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    gw_adc_source(adc, NULL);
    scope_set_source(1);
    scope_set_edge(false);
    scope_set_trigger_uv(162000);
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    scope_run(true);

    // Stop: two channels shown, then one channel captured unseen
    scope_set_display(2, true);
    poll_ms(5);  // two-channel records taken
    scope_set_display(2, false);
    unseen_ready();
    scope_run(false);
    stopped_record("stop after an unseen one-channel record", 1, false);

    // A new setup: one channel taken, two captured unseen, then 10 us/div asked and stopped before it completes
    scope_run(true);
    poll_ms(5);
    scope_set_display(2, true);
    unseen_ready();
    scope_set_timebase(10);
    scope_run(false);
    stopped_record("a setup after an unseen two-channel record, then stop", 1, false);
    struct scope_window w;  // the record's own rate, not 10 us/div's, drawn at 10 us/div
    struct scope_display d;
    scope_window(&w);
    scope_display(&d);
    CHECK(w.rate_hz == 125e6 && d.rate_hz == 125e6f && sc.cap.tb == 9 && !sc.cap.one);
    CHECK(w.col16 == 50U << 16 && fabsf(d.s_per_col - 4e-7f) < 1e-12f);

    // CH2's attenuator: one channel taken, two captured unseen, CH2 to 500 mV/div, stop
    scope_set_timebase(9);
    scope_set_display(2, false);
    scope_run(true);
    poll_ms(5);
    scope_set_display(2, true);
    unseen_ready();
    scope_set_range_ch(2, 5);
    scope_run(false);
    stopped_record("CH2's attenuator after an unseen two-channel record, then stop", 1, false);
    scope_set_range_ch(2, 4);

    // Single: a record completed unseen, then CH1's attenuator: that record is shown, but the Single ends only with one
    // captured after the lines settled
    scope_run(true);
    poll_ms(300);  // CH2's lines back: the gateware's 100 ms rest, then 100 ms settling
    struct scope_info si;
    scope_info(&si);
    unsigned singles = si.singles;
    scope_set_timebase(12);  // 50 us/div: a record of 640 us, not over between two polls
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(capturing, 20);  // armed or past: a trigger comes within a period of the signal
    uint64_t end = gw_time_ns() + 20000000U;
    while (!(fpga_read(0x1A) & 8) && gw_time_ns() < end) gw_run_us(20);
    scope_info(&si);
    CHECK(si.running && (fpga_read(0x1A) & 0xF) == 0xD);  // still running, its record done but not taken
    uint64_t t_att = gw_time_ns();
    scope_set_range_ch(1, 5);
    scope_poll();
    scope_info(&si);
    CHECK(si.running && si.singles == singles);
    poll_until(stopped, 400);
    scope_info(&si);
    printf("Single over an attenuator change: stopped %.1f ms after it\n", (gw_time_ns() - t_att) / (double)gw_ms_ns());
    CHECK(stopped() && si.singles == singles + 1 && gw_time_ns() - t_att >= 99ULL * gw_ms_ns() && sc.ch1.rec_range == 5);
    scope_set_range_ch(1, 4);
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    poll_ms(300);

    // The lease's wait for a record begun after a setup (zoyi_scpi.c): Auto waits for its own trigger too, 100 ms
    scope_run(true);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    uint32_t a = scope_fresh_ms();
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    uint32_t n = scope_fresh_ms();
    printf("fresh record: Auto %u ms, Normal %u ms at 5 us/div\n", a, n);
    CHECK(a >= 105 && n == 5);  // 8000 values of 8 ns and an eighth: 0.07 ms
    scope_set_sweep(SCOPE_SWEEP_AUTO);
}

// Positions past half a record: the trigger before the record, by ACQ_DELAY. The record is the stream DELAY words on,
// the trigger where the stream crosses the level, the panel the record at x 160 - h. A 37-clock sine shows a word off.
static void delayed(void) {
    sig[0] = (struct sig){.period = 37, .amp = 100, .phase = 5, .on = true};
    sig[1] = (struct sig){.period = 53, .amp = 60, .on = true};
    scope_set_display(2, true);
    static const struct {
        unsigned tb;
        int32_t h;          // INT32_MAX: as far as scope.c allows (stock's 5 M values)
        double per_col;     // values a column
        const char *what;
    } cases[] = {
        {9, 40, 25, "5 us/div, h 40: the trigger 1,000 values early"},
        {9, -40, 25, "5 us/div, h -40: 1,000 values late"},
        {9, 3000, 25, "5 us/div, h 3000: 71,000 words of delay"},
        {0, INT32_MAX, 0.025, "5 ns/div, the largest h: 5 M words"},
        {0, -4000, 0.025, "5 ns/div, h -4000: 100 values late"},
    };
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        scope_set_sweep(SCOPE_SWEEP_AUTO);  // running: stopped, h stays within the record held
        scope_set_timebase(cases[k].tb);
        scope_set_hoff(cases[k].h);
        int32_t h = scope_hoff();
        double want = DEEP_LEN / 2.0 - h * cases[k].per_col;
        single_capture(false, 1, false, cases[k].what, want);
        uint32_t delay = fpga_read(0x20) | (uint32_t)fpga_read(0x21) << 16;
        printf("  h %ld, ACQ_DELAY %lu, PRE %u\n", (long)h, (unsigned long)delay, fpga_read(0x14));
        double past = h * cases[k].per_col - DEEP_LEN / 2.0;  // values before the record's first
        if (past > 0)
            CHECK(fpga_read(0x14) == 0 && fabs(delay - past) <= 1);
        else
            CHECK(delay == 0 && fabs(fpga_read(0x14) + past) <= 1);
        CHECK(h != INT32_MAX || delay > 4900000);
        if (past < 0 && h > -150) {  // the trigger's column on the screen readout, x 160 - h
            int8_t scr[SCOPE_SCREEN_POINTS];
            unsigned c = (unsigned)(148 - h);
            CHECK(scope_read_screen(1, scr, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);
            CHECK(scr[2 * c] >= level_now() - 3 && scr[2 * c + 1] <= level_now() + 3);
        }
        wait_drawn();
        struct scope_window w;
        scope_window(&w);
        unsigned wrong, cols = panel_check(rec1, cases[k].per_col, w.trig + (h - 148.5) * cases[k].per_col, &wrong);
        printf("  traces: CH1 checked in %u of 300 columns, %u wrong\n", cols, wrong);
        CHECK(cols == 299 && wrong == 0);
    }
    scope_set_hoff(0);
}

// 5 ns/div: 0.025 values a column, which TRACE_STEP alone gave as 6/256. A sine of 3 clocks (24 ns) is 120 columns on
// the panel: the rising crossings of its middle row, found to a fraction of a pixel, are that far apart within one.
static void fine_step(void) {
    sig[0] = (struct sig){.period = 3, .amp = 100, .phase = 0.4, .on = true};
    sig[1].on = false;
    scope_set_display(2, true);
    scope_set_timebase(0);
    single_capture(false, 1, false, "5 ns/div, a 3-clock sine", DEEP_LEN / 2.0);
    wait_drawn();
    const uint16_t *px = gw_panel_frame();
    double mid[300], cross[4];
    unsigned n = 0;
    for (unsigned c = 0; c < 300; c++) {
        int top = -1, bottom = -1;
        for (int y = 20; y < 220; y++)
            if (px[y * 320 + 12 + c] == 0xF800) {
                top = top < 0 ? y : top;
                bottom = y;
            }
        mid[c] = top < 0 ? -1 : (top + bottom) / 2.0;
        if (c > 0 && mid[c - 1] >= 119 && mid[c] >= 0 && mid[c] < 119 && n < 4)
            cross[n++] = c - 1 + (mid[c - 1] - 119) / (mid[c - 1] - mid[c]);
    }
    double period = n >= 2 ? (cross[n - 1] - cross[0]) / (n - 1) : 0;
    printf("5 ns/div: %u rising crossings, %.2f columns apart (120 wanted)\n", n, period);
    CHECK(n >= 2 && fabs(period - 120) <= 1);
}

static void roll(void) {
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(22);  // 100 ms/div: rolling
    scope_poll();
    for (int k = 0; k < 100 && (fpga_read(0x1A) & 7) != 2; k++) gw_run_us(200);  // after a trace pass under way
    CHECK((fpga_read(0x11) & 0x40) && (fpga_read(0x1A) & 7) == 2);
    scope_run(false);
    CHECK((fpga_read(0x1A) & 7) == 0);
    scope_set_timebase(9);
    scope_run(true);
}

// Every range on both channels: the gain and coupling pins as stock's 58 and 29 hold them (stockfront.py), FE_ATT
// written only when a channel's attenuator bit changes; the lines moved at most every 100 ms, no capture meanwhile
static void front_end(void) {
    static const uint8_t gain[10] = {3, 0, 2, 6, 4, 3, 0, 1, 6, 4};  // scope.c's ranges[]
    struct gw_pins p;
    scope_set_display(2, true);
    scope_set_input(2, SCOPE_IN_AC);
    scope_set_bwl(2, true);
    n_att = 0;
    gw_get_pins(&p);
    att_pins = p.fe_att;
    uint64_t t_ask, ms = gw_ms_ns();  // the gateware's rest is of the MCU's milliseconds in either model
    bool pins_ok = true;
    for (int ch = 1; ch <= 2; ch++) {
        int was = scope_chan(ch)->range;
        for (int r = 0; r < 10; r++) {
            scope_set_range_ch(ch, r);
            gw_get_pins(&p);
            int g1 = gain[sc.ch1.range], g2 = gain[sc.ch2.range];
            pins_ok = pins_ok && p.fe_gain == (g1 | g2 << 3) && p.fe_dc == 1 && p.fe_bwl == 2;
            watch_att();
        }
        scope_set_range_ch(ch, was);
        watch_att();
    }
    CHECK(pins_ok);
    static const uint16_t want[] = {0x101, 0x100, 0x202, 0x200};  // CH1 up at 500 mV, down; CH2 the same
    CHECK(n_att == 4 && memcmp(att_writes, want, sizeof want) == 0);
    CHECK((fpga_read(0x1A) & 7) == 0);  // the capture stopped for the switch

    // The ladder asked and withdrew within the gateware's rest: the pins never moved. Then CH1 to 500 mV: at once,
    // or 100 ms after configuration; and back at once, which comes 100 ms after that.
    CHECK(changes == 0 && att_pins == 0);
    poll_until(idle_att, 1);
    scope_set_range_ch(1, 5);
    t_ask = gw_time_ns();
    while (changes < 1 && gw_time_ns() < t_ask + 110ULL * ms) {
        gw_run_us(20);
        watch_att();
    }
    scope_set_range_ch(1, 4);
    while (changes < 2 && gw_time_ns() < t_ask + 220ULL * ms) {
        gw_run_us(20);
        watch_att();
    }
    uint64_t first_ok = t_ask > 100 * ms ? t_ask : 100 * ms;
    printf("attenuator: %u changes, the first %.2f ms after it was asked, %.2f ms apart\n", changes,
           (double)(t_change[0] - t_ask) / (double)ms, changes == 2 ? (double)(t_change[1] - t_change[0]) / (double)ms : 0.0);
    // each seen up to a step of 20 us late
    CHECK(changes == 2 && t_change[0] < first_ok + ms && t_change[1] - t_change[0] + 20000U >= 100 * ms);
    CHECK(att_pins == 0 && idle_att());
    // No capture until the switch has settled, then they run again
    uint64_t t_settle = 0;
    while (gw_time_ns() < t_change[1] + 150 * ms) {
        scope_poll();
        if ((fpga_read(0x1A) & 7) != 0) {
            t_settle = gw_time_ns();
            break;
        }
    }
    printf("captures again %.1f ms after the lines moved\n", (double)(t_settle - t_change[1]) / (double)ms);
    CHECK(t_settle >= t_change[1] + 99 * ms);  // 100 ms of board_millis, whole ms
}

// Booted at 500 mV/div: the attenuator moves once the gateware's rest since configuration is over; until it has
// settled no capture starts, then a Single completes with the record as the stream
static void boot_500mv(void) {
    boot(5);
    struct gw_pins p;
    gw_get_pins(&p);
    CHECK(p.fe_att == 0);  // asked; the pins wait for the rest
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 13, .on = true};
    sig[1].on = false;
    gw_adc_source(adc, NULL);
    scope_set_display(2, false);
    scope_set_timebase(9);
    scope_set_trigger_uv(405000);  // 20 counts at 500 mV/div
    uint64_t moved = 0, first = 0, ms = gw_ms_ns();
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    while (gw_time_ns() < 400 * ms && !first) {
        scope_poll();
        gw_get_pins(&p);
        if (!moved && p.fe_att == 1) moved = gw_time_ns();
        if (fpga_read(0x1A) & 7) first = gw_time_ns();
    }
    printf("500 mV/div at boot: the lines moved at %.1f ms, the first capture at %.1f ms\n", (double)moved / (double)ms,
           (double)first / (double)ms);
    CHECK(moved >= 99 * ms && moved < 102 * ms && first >= moved + 99 * ms);
    CHECK(n_att == 1 && att_writes[0] == 0x101);  // one write, CH1 alone (CH2's line is as stored): no safe range first
    single_capture(false, 1, false, "500 mV/div after the move", DEEP_LEN / 2.0);

    // A restart with the lines high (the main image again, the gateware as it was): locked, scope_init at the
    // compiled defaults, then the stored ranges. CH1 stored as it is: no FE_ATT write; at 200 mV: one, CH1's
    for (int stored = 5; stored >= 4; stored--) {
        fpga_write(0x0C, 0);  // locked: every group shut, the attenuators' lines as they are
        poll_ms(1);
        sc.ch1.range = 6, sc.ch1.uv = 1000000;
        sc.ch2.range = 3, sc.ch2.uv = 100000;
        n_att = 0;
        scope_init();
        scope_set_depth(8000);  // a set length: the timebases' own rates, which this test computes with
        scope_set_range_ch(1, stored);
        scope_set_range_ch(2, 4);
        CHECK(n_att == 0);
        scope_settled();
        gw_get_pins(&p);
        printf("restart, CH1 stored at range %d: FE_ATT writes %u, lines %u\n", stored, n_att, p.fe_att);
        CHECK(stored == 5 ? n_att == 0 : n_att == 1 && att_writes[0] == 0x100);
        poll_ms(150);
        gw_get_pins(&p);
        CHECK(p.fe_att == (stored == 5 ? 1 : 0));
    }
    CHECK(gw_bus_errors() == 0);
    gw_close();
}

// A gateware of another map: the backend logs and writes nothing, whatever the scope is asked
static void other_version(void) {
    other_map = true;
    boot(4);
    struct scope_display d;  // no format planned yet: drawn and measured without one (a division by zero before)
    scope_display(&d);
    struct scope_meas m;
    scope_measure(1, &m);
    CHECK(d.map_span == 0 && m.max == m.pos && m.min == m.pos && m.periods == 0);
    n_writes = 0;
    scope_set_timebase(10);
    scope_set_range_ch(1, 5);
    scope_set_display(2, true);
    scope_set_hoff(100);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    for (int k = 0; k < 200; k++) scope_poll();
    int8_t scr[SCOPE_SCREEN_POINTS];
    scope_read_screen(1, scr, SCOPE_SCREEN_POINTS);
    printf("another map: %u writes after boot, OPEN %04X\n", n_writes, fpga_read(0x0D));
    CHECK(n_writes == 0 && fpga_read(0x0D) == 0x10);  // the generator's group only, as the test opened it
    gw_close();
    other_map = false;
}

struct part {
    const char *name;
    void (*run)(void);
};

// front_end needs the gateware's attenuator rest since boot; unseen comes last, as CH2's attenuator settles 200 ms after it
static const struct part parts[] = {
    {"captures", captures},
    {"roll", roll},
    {"front_end", front_end},
    {"peak_two", peak_two},
    {"ch2_source", ch2_source},
    {"delayed", delayed},
    {"fine_step", fine_step},
    {"readout", readout},
    {"unseen", unseen},
};
#define PARTS (sizeof parts / sizeof parts[0])

static const struct part boots[] = {{"boot_500mv", boot_500mv}, {"other_version", other_version}};  // each its own boot

static bool wanted(int argc, char **argv, const char *name) {  // the parts named, all of them without a name
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], name)) return true;
    return argc < 2;
}

int main(int argc, char **argv) {
    unsigned ran = 0;
    if (argc > 1 && !strcmp(argv[1], "older")) {  // then the parts
        older = true;
        argc--;
        argv++;
    }
    for (unsigned i = 0; i < PARTS; i++) {
        if (!wanted(argc, argv, parts[i].name)) continue;
        if (!ran++) {
            boot(4);
            signals();
        }
        parts[i].run();
    }
    if (ran) {
        CHECK(gw_bus_errors() == 0);
        printf("%llu clocks (%.2f ms model time)\n", (unsigned long long)gw_clocks(), (double)gw_time_ns() / 1e6);
        gw_close();
    }
    for (unsigned i = 0; i < 2; i++) {
        if (!wanted(argc, argv, boots[i].name)) continue;
        boots[i].run();
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS + 2 : (unsigned)argc - 1U));  // a name that fits none would pass for nothing
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
