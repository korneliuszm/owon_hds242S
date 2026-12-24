// A stopped record zoomed and moved under our gateware (docs/gateware-firmware.md "Stopped: zoom and move"), on its
// Verilated core (gw_model.h): the window, the 600 points, the traces on the panel and the readings against the record
// at every timebase that can draw it; the limits, HOR's step over them, V/div and position, what Run then captures;
// interleaved, peak and high resolution, and roll before and after its ring's end.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "oscfmt.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "sinc.h"
#include "timebase.h"
#include "vdiv.h"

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

// A sine about `off` counts, the position set: the position DAC moves the signal before the ADC
static double period = 277, amp = 70, off;

static int8_t sample_at(int k, double t) {
    (void)k;
    return (int8_t)lround(off + amp * sin(2 * M_PI * fmod(t, period) / period));
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    static struct gw_memo memo;
    s->a_rise = s->a_fall = (uint8_t)gw_memo_at(&memo, period, amp, off, 0, sample_at, 0, (double)clock);
    s->b_rise = s->b_fall = (uint8_t)gw_memo_at(&memo, period, amp, off, 0, sample_at, 0, (double)clock + 0.5);
}

static void poll_ms(unsigned ms) {  // of the MCU's, a pass each
    while (ms--) gw_run_us(gw_ms_ns() / 1000U), scope_poll();
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;
}

static void single(void) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    uint64_t end = gw_time_ns() + 200000000U;
    while (!stopped() && gw_time_ns() < end) scope_poll();
    CHECK(stopped() && scope_can_zoom());
}

static void wait_drawn(void) {
    uint32_t f0 = gw_panel_frames();
    uint64_t end = gw_time_ns() + 200000000U;
    while ((!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 2) && gw_time_ns() < end) gw_run_us(200);
    CHECK(gw_time_ns() < end);
}

static int8_t rec[65536];
static struct scope_window w;

static void read_record(void) {
    scope_window(&w);
    for (uint32_t a = 0; a < w.len; a += DEEP_LEN) {
        unsigned n = w.len - a < DEEP_LEN ? w.len - a : DEEP_LEN;
        CHECK(deep_read_at(1, rec + a, a, n) == (int)n);
    }
}

static double ns_of(unsigned tb) { return (double)timebase_ns(tb); }
static unsigned tb_now(void) {
    struct scope_info i;
    scope_info(&i);
    return i.timebase;
}

// The same of the sin(x)/x curve, which replaces the lines at a sample a column or less (test_gw_curve has it exact)
static bool curve_span(double x0, double x1, double *hi, double *lo) {
    int n = (int)w.len;
    if (x0 < 0 || x1 > n - 1) return false;
    *hi = -999, *lo = 999;
    for (int j = 0; j <= 4; j++) {
        double x = x0 + (x1 - x0) * j / 4 + 1.0 / 128;
        int t = (int)floor(x);
        int16_t p[SINC_POINTS];
        for (int i = 0; i < (int)SINC_POINTS; i++) p[i] = (int16_t)(256 * rec[t - 7 + i < 0 ? 0 : t - 7 + i > n - 1 ? n - 1 : t - 7 + i]);
        double v = sinc_value(p, (unsigned)((x - t) * SINC_STEPS)) / 256.0;
        *hi = fmax(*hi, v), *lo = fmin(*lo, v);
    }
    return true;
}

// The highest and lowest the trace takes from value x0 to x1 of the record, between two points in proportion; false
// where that leaves the record
static bool span_of(double x0, double x1, double *hi, double *lo) {
    if (scope_can_sinc() && scope_sinc() && !w.peak && !w.roll && w.rate_hz >= 125e6 && w.col16 <= 65536) return curve_span(x0, x1, hi, lo);
    int vpp = w.peak ? 2 : 1, n = (int)w.len / vpp;
    double p0 = x0 / vpp, p1 = x1 / vpp;
    if (p0 < 0 || p1 > n - 1) return false;
    *hi = -999, *lo = 999;
    for (int e = 0; e < 2; e++) {
        double p = e ? p1 : p0, f = p - floor(p);
        int k = (int)floor(p), k1 = k + 1 < n ? k + 1 : k;
        double h = rec[k * vpp] * (1 - f) + rec[k1 * vpp] * f, l = rec[k * vpp + vpp - 1] * (1 - f) + rec[k1 * vpp + vpp - 1] * f;
        *hi = fmax(*hi, h), *lo = fmin(*lo, l);
    }
    for (int k = (int)ceil(p0); k <= (int)floor(p1); k++) *hi = fmax(*hi, rec[k * vpp]), *lo = fmin(*lo, rec[k * vpp + vpp - 1]);
    return true;
}

// The screen at timebase tb, value `mid` of the record in its centre (x 160, column 148.5): the window, the points from
// the record and from the pass, the panel with the trace moved to pos at gain g. Returns the columns inside the record.
static unsigned shown(unsigned tb, double per_col, double mid, double g, int pos, int rec_pos, const char *what) {
    scope_window(&w);
    double col = (double)w.col16 / 65536, start = (double)w.start16 / 65536;
    CHECK(tb_now() == tb && fabs(col / per_col - 1) < 0.003 && fabs(start + 148.5 * col - mid) < 0.5 + 0.02 * per_col);
    struct scope_display d;
    scope_display(&d);
    CHECK(fabs(d.s_per_col / (ns_of(tb) / 25e9) - 1) < 1e-6);
    if (!w.roll) CHECK(fabs(w.col_s / (ns_of(tb) / 25e9) - 1) < 1e-9 && fabs(start + (w.trig_col + 0.5) * per_col - w.trig) < 0.5 + 0.02 * per_col);
    int8_t early[SCOPE_SCREEN_POINTS], pts[SCOPE_SCREEN_POINTS];
    CHECK(scope_read_screen(1, early, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);  // no pass of this view yet
    wait_drawn();
    CHECK(scope_read_screen(1, pts, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);
    const uint16_t *px = gw_panel_frame();
    unsigned n = 0, bad = 0, bad_early = 0, bad_px = 0, seen_px = 0;
    for (unsigned c = 0; c < 299; c++) {
        double hi, lo, h3, l3;
        if (!span_of(start + c * col, start + (c + 1) * col, &hi, &lo)) continue;
        n++;
        bad += fabs(pts[2 * c] - hi) > 1.6 || fabs(pts[2 * c + 1] - lo) > 1.6;
        bad_early += fabs(early[2 * c] - hi) > 1.6 || fabs(early[2 * c + 1] - lo) > 1.6;
        if (!span_of(start + (c - 1.0) * col, start + (c + 2.0) * col, &h3, &l3)) continue;  // the pen: 3 columns
        int top = (int)lround(119 - ((h3 - rec_pos) * g + pos)), bottom = (int)lround(119 - ((l3 - rec_pos) * g + pos));
        top = top < 20 ? 20 : top > 219 ? 219 : top, bottom = bottom < 20 ? 20 : bottom > 219 ? 219 : bottom;  // drawn along the edge
        bool seen = false, stray = false;
        for (int y = 20; y < 220; y++) {
            if (px[y * 320 + 12 + c] != 0xF800) continue;
            seen = true;
            stray = stray || y < top - 2 - g || y > bottom + 2 + g;
        }
        seen_px++;
        bad_px += stray || !seen;
    }
    printf("%s: %.4f values a column, %u columns in the record: %u points wrong, %u before the pass, %u of %u on the panel\n",
           what, per_col, n, bad, bad_early, bad_px, seen_px);
    CHECK(bad == 0 && bad_early == 0 && bad_px == 0);
    return n;
}

static double item(enum oscfmt_item it) {
    struct scope_meas m;
    scope_measure(1, &m);
    double v;
    char f;
    return oscfmt_measure_value(it, &m, &v, &f) ? v : NAN;
}

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    sc.ch1.range = sc.ch2.range = 4, sc.ch1.uv = sc.ch2.uv = 200000;  // 200 mV/div both: the attenuators stay as configured
    scope_init();
    scope_settled();
    scope_set_probe(1, 1);
    gw_adc_source(adc, NULL);
    fpga_write(0x02, 1);
    for (unsigned k = 0; k < 19200; k++) fpga_write(0x01, 0);
    fpga_write(0x02, 0);
    fpga_write(0xC2, 0xF800);
    fpga_write(0xCD, 0x0841);
}

#define TB_5NS 0U
#define TB_1US 7U
#define TB_5US 9U

// One channel at 5 us/div, the whole memory: 65536 values of 4 ns, 50 a column
static void zoom(void) {
    scope_set_timebase(TB_5US);
    scope_set_hoff(40);
    single();
    read_record();
    CHECK(w.len == 65536 && w.rate_hz == 250e6);
    double mid = w.trig + 40 * 50.0;
    CHECK(shown(TB_5US, 50, mid, 1, 0, 0, "5 us/div as taken") == 299);
    double f = item(OSCFMT_PERIOD), pk = item(OSCFMT_PKPK);

    // In and out about the screen's centre: the position keeps its time, so its columns follow the scale
    CHECK(scope_set_timebase(TB_1US) && scope_hoff() == 200 && !scope_hoff_pending());
    CHECK(shown(TB_1US, 10, mid, 1, 0, 0, "1 us/div") == 299);
    CHECK(fabs(item(OSCFMT_PERIOD) / f - 1) < 0.01 && fabs(item(OSCFMT_PKPK) - pk) < 0.01);  // the record's own times
    struct scope_display d;
    scope_display(&d);
    CHECK(d.trig_x == -200 && abs(d.map_start - (int)(mid - 148.5 * 10)) <= 1 && d.map_span == 3000 && d.rate_hz == 250e6f);
    CHECK(scope_set_timebase(3) && scope_hoff() == 4000);  // 50 ns/div
    CHECK(shown(3, 0.5, mid, 1, 0, 0, "50 ns/div: between the samples") == 299);
    CHECK(scope_set_timebase(TB_5NS));
    shown(TB_5NS, 0.05, mid, 1, 0, 0, "5 ns/div");
    CHECK(scope_set_hoff(scope_hoff() + 1000));  // a pan there: 50 values on
    shown(TB_5NS, 0.05, mid + 50, 1, 0, 0, "5 ns/div, panned");
    CHECK(scope_set_timebase(TB_5US) && scope_hoff() == 41 && scope_set_hoff(40));

    // Out to 256 values a column. Past that the timebase is taken for Run, the record drawn as it was taken
    CHECK(scope_set_timebase(11) && scope_hoff() == 10 && shown(11, 200, mid, 1, 0, 0, "20 us/div") == 299);
    scope_window(&w);
    CHECK(deep_read_at(1, rec + 60000, 60000, 5000) == 5000 && w.len == 65536 && w.rate_hz == 250e6);
    CHECK(!scope_timebase_waits() && scope_set_timebase(12) && tb_now() == 12 && scope_timebase_waits());
    for (int k = 0; k < 2; k++) {
        wait_drawn();
        scope_display(&d);
        scope_window(&w);
        CHECK(fabs(d.s_per_col / 2e-7 - 1) < 1e-5 && d.trig_x == -40 && w.col16 == 50U << 16 && scope_hoff_pending());
        CHECK(fabs((w.start16 + 148.5 * w.col16) / 65536.0 - mid) < 2);
        scope_set_hoff(300);  // the position too waits
    }
    CHECK(!scope_set_timebase(29));
    for (unsigned t = 13; t < 29; t++) scope_timebase_step();  // HOR takes every one, and wraps
    CHECK(tb_now() == 28 && scope_timebase_waits());
    scope_timebase_step();
    CHECK(tb_now() == TB_5NS && !scope_timebase_waits());
    scope_set_timebase(TB_5US);
    scope_set_hoff(40);

    // A host's next Single at a timebase the record can't follow: TIM:SCAL, SING
    scope_set_timebase(13);
    single();
    scope_window(&w);
    CHECK(scope_timebase_applied() == 13 && w.len == 65536 && fabs(w.col_s / 4e-6 - 1) < 1e-9);
    scope_set_timebase(TB_5US);
    scope_run(true);
    single();

    // The pan's limits: the screen's centre on the record, within a column, at any scale
    static const struct {
        unsigned tb;
        int32_t h;
        double per, at;
        const char *what;
    } ends[] = {{TB_5US, -1000000, 50, 0, "at the record's start"}, {TB_5US, 1000000, 50, 65536, "at its end"}, {TB_1US, 1000000, 10, 65536, "its end at 1 us/div"}};
    for (unsigned k = 0; k < 3; k++) {
        CHECK(scope_set_timebase(ends[k].tb) && !scope_set_hoff(ends[k].h));
        scope_window(&w);
        mid = ((double)w.start16 + 148.5 * w.col16) / 65536;
        CHECK(fabs(mid - ends[k].at) <= ends[k].per && shown(ends[k].tb, ends[k].per, mid, 1, 0, 0, ends[k].what) > 140);
    }

    // A position off the record but within a run's reach (a host's next capture) waits for Run, whichever of it and the
    // timebase comes first; keys come back to the record
    for (int k = 0; k < 2; k++) {
        int32_t far = k ? 800 : 2000;
        CHECK(scope_set_timebase(k ? TB_1US : TB_5US) && scope_set_hoff(k ? 4000 : 2000) && scope_set_timebase(TB_5US));
        scope_window(&w);
        double reach = ((double)w.len - (double)w.trig) / 50;  // columns from the trigger to the record's end
        printf("a position of %d columns, the record's end at %.1f: %d shown\n", (int)far, reach, (int)scope_hoff_shown());
        CHECK(scope_hoff() == far && scope_hoff_pending() && fabs(scope_hoff_shown() - reach) <= 2);
        mid = ((double)w.start16 + 148.5 * w.col16) / 65536;
        CHECK(fabs(mid - 65536) <= 50);  // the screen's centre on the record's last value
        if (k == 0) CHECK(scope_hoff_step(-1) && !scope_hoff_pending() && scope_hoff() == scope_hoff_shown());
        CHECK(scope_set_hoff(far));
        scope_run(true);
        CHECK(scope_hoff() == far && scope_hoff_shown() == far && !scope_hoff_pending());
        scope_set_hoff(0);
        single();
    }
    scope_set_timebase(TB_1US);
    scope_set_hoff(1000000);

    // Run captures at the timebase shown, the position within what a running record reaches
    scope_run(true);
    struct scope_info i;
    scope_info(&i);
    int32_t h = scope_hoff();
    CHECK(i.running && scope_timebase_applied() == TB_1US && h == scope_hoff_shown() && scope_set_hoff(h));
    scope_set_hoff(0);

    // A set length, 8000 values of 8 ns: all of them on screen
    scope_set_depth(8000);
    scope_set_timebase(TB_5US);
    single();
    read_record();
    CHECK(w.len == 8000 && w.step == 25 && scope_set_timebase(12));
    scope_window(&w);
    CHECK(w.step == 250);
    unsigned all = shown(12, 250, w.trig, 1, 0, 0, "8000 values at 50 us/div");
    CHECK(all >= 30 && all <= 32 && scope_set_timebase(13) && scope_timebase_waits());
    scope_run(true);
    scope_set_depth(65536);
}

// Trig point at 10 %: a stopped zoom keeps the screen's middle (owner), a running timebase change the trigger's place
static void tref(void) {
    scope_set_timebase(TB_5US);
    scope_set_tref(SCOPE_TREF_LEFT);
    CHECK(scope_hoff() == SCOPE_TREF_COLUMNS);
    single();
    read_record();
    double mid = w.trig + SCOPE_TREF_COLUMNS * 50.0;
    CHECK(shown(TB_5US, 50, mid, 1, 0, 0, "10 % at 5 us/div") == 299);
    CHECK(scope_set_timebase(TB_1US) && scope_hoff() == 5 * SCOPE_TREF_COLUMNS && !scope_hoff_pending());
    CHECK(shown(TB_1US, 10, mid, 1, 0, 0, "10 %, zoomed to 1 us/div") == 299);
    CHECK(scope_set_timebase(TB_5US) && scope_hoff() == SCOPE_TREF_COLUMNS);  // back: as it was
    scope_run(true);
    CHECK(scope_set_timebase(TB_1US) && scope_hoff() == SCOPE_TREF_COLUMNS);
    scope_set_tref(SCOPE_TREF_CENTER);
    CHECK(scope_hoff() == 0 && scope_set_timebase(TB_5US));
}

// The trace moved and its V/div changed: the panel follows, the volts stay the record's
static void move(void) {
    scope_set_timebase(TB_5US);
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // captures that follow by themselves: the view is written once, at Run
    poll_ms(40);
    scope_run(false);
    CHECK(scope_set_range_ch(1, 3) && scope_set_pos(1, 12));
    scope_run(true);
    CHECK(fpga_read(0xD4) == 0x100 && (int16_t)fpga_read(0xD6) == 0);
    scope_set_range_ch(1, 4);

    off = 20;
    CHECK(scope_set_pos(1, 20));
    scope_set_trigger_uv(0);
    scope_set_timebase(TB_5US);
    single();
    read_record();
    shown(TB_5US, 50, w.trig, 1, 20, 20, "at +20 counts");
    double mx = item(OSCFMT_MAX), mn = item(OSCFMT_MIN), avg = item(OSCFMT_AVERAGE), rms = item(OSCFMT_RMS);
    printf("  %.4f to %.4f V, mean %.4f, RMS %.4f\n", mn, mx, avg, rms);
    double hi = -999, lo = 999, sum = 0, sq = 0;  // the same from the values in view, the position taken off
    unsigned n = 300 * w.step, from = (unsigned)(w.start16 >> 16);
    for (unsigned k = from; k < from + n; k++) {
        double v = (rec[k] - 20) * 0.008;
        hi = fmax(hi, v), lo = fmin(lo, v), sum += v, sq += v * v;
    }
    CHECK(fabs(mx - hi) < 0.009 && fabs(mn - lo) < 0.009 && fabs(avg - sum / n) < 0.001 && fabs(rms - sqrt(sq / n)) < 0.002);
    CHECK(fabs(avg) < 0.08);  // about 0 V: the fallback trims' own offset is left
    CHECK(scope_set_pos(1, -45) && scope_read_screen(1, rec, 600) == 600);
    read_record();
    shown(TB_5US, 50, w.trig, 1, -45, 20, "moved to -45");
    CHECK(item(OSCFMT_MAX) == mx && item(OSCFMT_MIN) == mn && fabs(item(OSCFMT_RMS) - rms) < 1e-9);
    struct scope_channel c;
    scope_channel(1, &c);
    CHECK(c.pos == -45 && c.rec_pos == 20 && c.rec_range == 4);
    CHECK(scope_set_range_ch(1, 3));  // 100 mV/div: twice the size about 0 V
    shown(TB_5US, 50, w.trig, 2, -45, 20, "and at 100 mV/div");
    CHECK(scope_set_pos(1, 30) && scope_set_timebase(TB_1US));
    shown(TB_1US, 10, w.trig, 2, 30, 20, "zoomed too");
    CHECK(item(OSCFMT_MAX) == mx && item(OSCFMT_MIN) == mn);
    CHECK(scope_set_range_ch(1, 0) && (int16_t)fpga_read(0xD6) == 30 - 20 * 20);  // 10 mV/div
    scope_set_range_ch(1, 4);
    off = 30;
    scope_run(true);
    scope_channel(1, &c);
    printf("  Run: position %d, the record's %d, TRACE_POS %d\n", c.pos, c.rec_pos, (int16_t)fpga_read(0xD6));
    CHECK(c.pos == 30 && c.rec_pos == 30 && (int16_t)fpga_read(0xD6) == 0);
    off = 0;
    scope_set_pos(1, 0);
}

// Clipped samples stay clipped: the flag is of the counts sampled, wherever the trace was moved
static void clipped(void) {
    amp = 127;
    scope_set_timebase(TB_5US);
    single();
    wait_drawn();
    struct scope_meas m;
    double v;
    char f;
    for (int pos = 0; pos >= -60; pos -= 60) {
        CHECK(scope_set_pos(1, pos) && (wait_drawn(), true));
        scope_measure(1, &m);
        CHECK(oscfmt_measure_value(OSCFMT_MAX, &m, &v, &f) && f == '>' && oscfmt_measure_value(OSCFMT_MIN, &m, &v, &f) && f == '<');
    }
    amp = 70;
    scope_set_pos(1, 0);
    scope_run(true);
    scope_set_pos(1, 0);
}

// The other formats: interleaved, (max, min) pairs, high resolution's sums
static void formats(void) {
    scope_set_timebase(5);  // 200 ns/div, 250 MS/s
    single();
    read_record();
    double per = (double)w.col16 / 65536, mid = w.trig;
    CHECK(w.rate_hz == 250e6);
    shown(5, per, mid, 1, 0, 0, "interleaved, as taken");
    CHECK(scope_set_timebase(2) && scope_set_timebase(8));
    shown(8, per * 10, mid, 1, 0, 0, "interleaved at 2 us/div");
    for (int m = 1; m <= 2; m++) {
        period = 2770;
        scope_run(true);
        CHECK(scope_set_acq(m == 1 ? SCOPE_ACQ_PEAK : SCOPE_ACQ_HRES) && scope_set_timebase(12));  // 50 us/div
        single();
        read_record();
        per = (double)w.col16 / 65536, mid = w.trig;
        const char *name = m == 1 ? "peak" : "high resolution";
        CHECK(w.peak == (m == 1));
        printf("%s: %u values at %.0f S/s\n", name, (unsigned)w.len, w.rate_hz);
        shown(12, per, mid, 1, 0, 0, name);
        CHECK(scope_set_timebase(8) && shown(8, per / 25, mid, 1, 0, 0, "  in, at 2 us/div") == 299);
        CHECK(scope_set_timebase(13) && shown(13, per * 2, mid, 1, 0, 0, "  out, at 100 us/div") > 190);
        scope_set_acq(SCOPE_ACQ_SAMPLE);  // the next capture's: the record stays what it is
        CHECK(scope_set_timebase(11) && shown(11, per * 0.4, mid, 1, 0, 0, "  20 us/div") == 299);
    }
    // High resolution's sums reach TRACE_GAIN's limit at a smaller gain (at 20 us/div x5): the record's 0 V stays at the position
    off = 20;
    scope_set_pos(1, 20);
    scope_set_trigger_uv(0);
    for (unsigned tb = 11; tb <= 13; tb++) {
        scope_run(true);
        CHECK(scope_set_acq(SCOPE_ACQ_HRES) && scope_set_timebase(tb));
        single();
        double unity = fpga_read(0xD4);
        for (int r = 3; r >= 0; r--) {
            CHECK(scope_set_range_ch(1, r));
            double zero = 20 * fpga_read(0xD4) / unity + (int16_t)fpga_read(0xD6);
            if (fabs(zero - 20) > 1) printf("high resolution at timebase %u, range %d: 0 V drawn at %.1f counts, not 20\n", tb, r, zero);
            CHECK(fabs(zero - 20) <= 1);
        }
        scope_set_range_ch(1, 4);
    }
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    off = 0;
    scope_set_pos(1, 0);
    period = 277;
    scope_run(true);
}

// Roll: its screen at the Stop ends at the newest value; zoomed about its centre, it never shows past that one, nor
// further back than the ring. A short divider, written behind the backend, fills the ring soon.
static void roll_at(uint32_t words, int32_t h) {
    period = 20000;
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(13);
    scope_set_hoff(h);
    scope_set_timebase(22);  // 100 ms/div
    int32_t set = scope_hoff_setting();
    scope_poll();
    CHECK(fpga_read(0x11) & 0x40);
    fpga_write(0x12, 2);
    fpga_write(0x13, 0);
    fpga_write(0x10, 1);
    uint32_t c = 0;
    while (c < words) {
        scope_poll();
        c = fpga_read(0x1E) | (uint32_t)fpga_read(0x1F) << 16;
    }
    uint16_t start = fpga_read(0xD1), step = fpga_read(0xD2);
    (void)start;
    scope_run(false);
    CHECK(scope_can_zoom() && scope_hoff() == set && !scope_hoff_pending() && fpga_read(0xD2) == step);
    read_record();
    double per = (double)w.col16 / 65536, mid = w.len - 151.5 * per;
    printf("roll, %u words, h %d: %u values, %.2f a column\n", (unsigned)words, (int)set, (unsigned)w.len, per);
    CHECK(w.roll);
    struct scope_display d;
    scope_display(&d);
    CHECK(d.map_len == 0 && d.trig_x == -set);
    uint16_t before[4], after[4];
    for (int k = 0; k < 4; k++) before[k] = fpga_read((uint8_t)(0xD1 + (k == 3 ? 7 : k)));
    scope_set_hoff(scope_hoff());  // redrawn: where it was
    for (int k = 0; k < 4; k++) after[k] = fpga_read((uint8_t)(0xD1 + (k == 3 ? 7 : k)));
    CHECK(abs((int16_t)(before[0] - after[0])) <= 2 && before[1] == after[1] && before[3] == after[3]);
    bool wrapped = words >= 32768;
    if (wrapped) CHECK(shown(22, per, mid, 1, 0, 0, "  as stopped") >= 298);
    CHECK(scope_set_timebase(19));  // 10 ms/div
    shown(19, per / 10, mid, 1, 0, 0, "  10 ms/div");
    CHECK(!scope_set_hoff(1000000));  // the newest value at the right edge, the trace up to it
    scope_window(&w);
    CHECK(fabs((double)w.start16 / 65536 + 300.0 * w.col16 / 65536 - w.len) < per / 10 + 1);
    CHECK(scope_set_timebase(22) && scope_set_hoff(set));
    if (wrapped) {  // the ring holds twice the record: 30 divisions of it at 250 ms, no timebase of ours; 200 ms fits
        CHECK(scope_set_timebase(23));
        scope_window(&w);
        CHECK(fabs((double)w.start16 / 65536 + 300.0 * w.col16 / 65536 - w.len) < 2 * per + 1);
        shown(23, per * 2, (double)w.start16 / 65536 + 148.5 * w.col16 / 65536, 1, 0, 0, "  200 ms/div");
        CHECK(!scope_set_hoff(-1000000));
        scope_window(&w);
        CHECK(w.start16 / 65536 >= (int64_t)w.len - 65536);
        CHECK(deep_read_at(1, rec, 0, 10) == 10);
        CHECK(scope_set_timebase(24) && scope_timebase_waits());  // more than the ring
        scope_window(&w);
        CHECK(fabs((double)w.start16 / 65536 + 148.5 * w.col16 / 65536 - mid) < 2 && w.col16 == (uint64_t)llround(per * 65536));
    }
    scope_set_hoff(0);
    CHECK(scope_set_timebase(TB_1US) && scope_timebase_waits());  // 100 ms/div's values are too few for that
    period = 277;
    scope_run(true);
    scope_set_timebase(TB_5US);
    scope_set_hoff(0);
}

static void roll(void) {
    roll_at(20000, 0);
    roll_at(32768 + 5000, 0);
    roll_at(32768 + 9000, 3000);
}

static bool running(void) {
    struct scope_info i;
    scope_info(&i);
    return i.running;
}

// A sweep chosen while stopped keeps the record, zoomed as it is, and acts at Run; SING arms at once
static void sweep(void) {
    scope_set_timebase(TB_5US);
    single();
    read_record();
    static int8_t was[65536];
    memcpy(was, rec, sizeof was);
    uint32_t len = w.len;
    CHECK(scope_set_timebase(TB_1US));
    static const enum scope_sweep to[] = {SCOPE_SWEEP_AUTO, SCOPE_SWEEP_SINGLE, SCOPE_SWEEP_NORMAL};
    for (unsigned k = 0; k < 3; k++) {
        scope_choose_sweep(to[k]);
        poll_ms(20);
        CHECK(stopped() && !running() && scope_can_zoom() && tb_now() == TB_1US);
    }
    read_record();
    CHECK(w.len == len && !memcmp(was, rec, len));
    shown(TB_1US, 10, w.trig, 1, 0, 0, "kept over three choices");
    scope_run(true);  // Normal: goes on capturing
    poll_ms(40);
    struct scope_info i;
    scope_info(&i);
    CHECK(i.running && i.state == SCOPE_TRIG);
    scope_choose_sweep(SCOPE_SWEEP_SINGLE);  // running, at once: one capture, then stopped
    poll_ms(40);
    CHECK(stopped());
    scope_run(true);  // Run after a finished Single: another
    CHECK(running());
    poll_ms(40);
    CHECK(stopped());
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    CHECK(running());
    scope_set_sweep(SCOPE_SWEEP_AUTO);
}

// No record yet (boot, or a Stop in the first capture): nothing to draw, so as before: at Run
static void none_yet(void) {
    scope_set_timebase(16);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    amp = 0;
    scope_run(false);
    scope_run(false);  // a capture that wrote over the record waits: dropped
    if (scope_has_record()) return;
    CHECK(!scope_can_zoom() && scope_set_timebase(9) && !scope_set_pos(1, 10));
}

// Timebase > Fine: a Single at 3.47 us/div (65536 values of 4 ns, 34.7 a column), drawn, measured, a fine step
// stopped, and Fine off back on the list's nearest step
static void fine(void) {
    amp = 70, off = 0;
    scope_set_depth(65536);
    scope_set_tref(SCOPE_TREF_CENTER);
    CHECK(scope_can_fine() && scope_set_vernier(true) && scope_vernier());
    unsigned t = timebase_of_ns(3470);
    CHECK(timebase_is_fine(t) && scope_set_timebase(t) && tb_now() == t && !strcmp(scope_timebase_name(), "3.47us"));
    scope_run(true);
    scope_set_hoff(0);
    single();
    read_record();
    CHECK(w.len == 65536 && w.rate_hz == 250e6 && fabs(w.col_s / 138.8e-9 - 1) < 1e-9);
    CHECK(shown(t, 34.7, w.trig, 1, 0, 0, "3.47 us/div, fine") == 299);
    CHECK(fabs(item(OSCFMT_PERIOD) / (period * 8000) - 1) < 0.01);  // in ps: the signal's 277 clocks of 8 ns
    unsigned up = scope_timebase_next(true);
    CHECK(timebase_ns(up) == 3500 && scope_set_timebase(up));
    CHECK(shown(up, 35, w.trig, 1, 0, 0, "3.5 us/div, a fine step stopped") == 299);
    unsigned fast = timebase_of_ns(35);  // under a value a column: what the decode strip's boxes are placed by
    CHECK(timebase_is_fine(fast) && scope_set_timebase(fast));
    CHECK(shown(fast, 0.35, w.trig, 1, 0, 0, "35 ns/div, fine, zoomed") == 299);
    CHECK(scope_set_timebase(up));
    CHECK(scope_set_vernier(false) && tb_now() == 9 && !scope_vernier() && scope_timebase_next(true) == 10);
    scope_run(true);
}

// The highest and lowest rows of CH1's trace on the panel, columns c0 to c1
static void rows_of(unsigned c0, unsigned c1, int *top, int *bottom) {
    const uint16_t *px = gw_panel_frame();
    *top = 999, *bottom = -1;
    for (int y = 20; y < 220; y++) {
        for (unsigned c = c0; c <= c1; c++) {
            if (px[y * 320 + 12 + (int)c] != 0xF800) continue;
            *top = y < *top ? y : *top;
            *bottom = y;
        }
    }
}

// CH1 a sine of `volts` peak at a V/div, 0 V at pos: what the ADC gets at the range it is measured at
static double signal_at(uint32_t uv, double volts, int pos) {
    double range = vdiv_step_uv(vdiv_range(uv)) * 1e-6;
    amp = volts / range * 25, off = pos;
    return range / (uv * 1e-6);  // rows a count
}

// The level's register, its marker's row (scope_ui.c's), and the trace there: the record's at its trigger, the panel's
static void level_drawn(uint32_t uv, int pos, const char *what) {
    struct scope_trigger t;
    struct scope_channel c;
    scope_trigger(&t), scope_channel(1, &c);
    double count = c.range == c.rec_range ? scope_range_mv(c.range) * 40.0 : 0;
    double marker = (double)t.level_uv / uv * 25 + pos;
    if (count > 0) {
        double n = (double)t.level_uv / count + c.rec_pos;
        CHECK(fabs(n - lround(n)) < 1e-6);
        if (c.rec_pos == pos) CHECK((int8_t)fpga_read(0x31) == lround(n));
        CHECK(fabs(rec[(int)lround(w.trig)] - n) <= 2);
    }
    int top, bottom;
    rows_of(148, 148, &top, &bottom);
    printf("  level %.3f V: its marker on row %.1f, the trace at the trigger on %d-%d (%s)\n", (double)t.level_uv * 1e-6, 119 - marker,
           top, bottom, what);
    CHECK(119 - marker > top - 1.5 && 119 - marker < bottom + 1.5);
}

// Channel > Fine: running, a V/div between the steps is drawn by the display gain alone, with positions, readings and the
// trigger level right; then stopped, over other V/div, fine and not; high resolution, averages and roll
static void fine_vdiv(void) {
    static const struct {
        uint32_t uv;
        int pos;
    } at[] = {{200000, 0}, {190000, 0}, {150000, 0}, {150000, 30}, {101000, -25}, {90000, 0}, {51000, 10}, {21000, 0}, {21000, 40}, {200000, 20}};
    scope_set_depth(65536);
    scope_set_timebase(TB_5US);
    scope_set_hoff(0);
    CHECK(scope_set_vdiv_vernier(1, true) && scope_set_vdiv_uv(1, 200000) && scope_set_pos(1, 0));
    scope_set_trigger_uv(0);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    uint16_t lines = fpga_read(0x61), att = fpga_read(0x60);
    for (unsigned i = 0; i < sizeof at / sizeof at[0]; i++) {
        struct scope_channel was, c;
        scope_channel(1, &was);
        double volts = at[i].uv * 3e-6, g = signal_at(at[i].uv, volts, at[i].pos);  // 3 divisions up and down
        uint16_t starts = fpga_read(0x19);
        CHECK(scope_set_vdiv_uv(1, at[i].uv) && scope_set_pos(1, at[i].pos));
        CHECK(fpga_read(0xD4) == lround(256 * g));
        scope_channel(1, &c);
        CHECK(c.uv == at[i].uv && c.range == vdiv_range(at[i].uv) && c.rec_range == c.range);
        if (c.range == 4) CHECK(fpga_read(0x61) == lines);
        CHECK(fpga_read(0x60) == att);
        poll_ms(60);
        CHECK(fpga_read(0x19) != starts);
        int top, bottom;
        rows_of(0, 298, &top, &bottom);
        double hi = item(OSCFMT_MAX), lo = item(OSCFMT_MIN);
        printf("running at %u uV, %d: gain %04X, rows %d-%d, %.4f to %.4f V of %.4f\n", (unsigned)at[i].uv, at[i].pos, fpga_read(0xD4),
               top, bottom, lo, hi, volts);
        double want_top = 119 - (hi / (at[i].uv * 1e-6) * 25 + at[i].pos), want_low = 119 - (lo / (at[i].uv * 1e-6) * 25 + at[i].pos);
        CHECK(fabs(top - fmax(want_top, 20)) <= 2 + g / 2 && fabs(bottom - fmin(want_low, 219)) <= 2 + g / 2);
        // The fallback trims' gain, on the position too, and their offset, some 4 counts of the range
        CHECK(fabs((hi - lo) / (2 * volts) - 1) < 0.08 && fabs((hi + lo) / 2 / (scope_range_mv(c.range) * 4e-5)) < 5 + abs(at[i].pos) * 0.1);
    }

    // A Single at 150 mV/div and +20, the level half way up: the record in counts of 200 mV/div, drawn 1.33 times as tall
    double g = signal_at(150000, 0.3, 20);
    CHECK(scope_set_vdiv_uv(1, 150000) && scope_set_pos(1, 20) && scope_set_timebase(TB_1US));
    scope_set_trigger_uv(151000);
    single();
    read_record();
    CHECK(shown(TB_1US, (double)w.col16 / 65536, w.trig, g, 20, 20, "150 mV/div at +20") == 299);
    level_drawn(150000, 20, "150 mV/div");
    double pk = item(OSCFMT_PKPK), mx = item(OSCFMT_MAX), rms = item(OSCFMT_RMS);
    static const uint32_t zoom[] = {130000, 200000, 199000, 101000, 83000, 100000, 500000, 730000};
    for (unsigned i = 0; i < sizeof zoom / sizeof zoom[0]; i++) {
        char what[32];
        int pos = i % 2 ? -15 : 20;
        if (vdiv_range(zoom[i]) >= 5) continue;  // the attenuators' own tests move them
        CHECK(scope_set_vdiv_uv(1, zoom[i]) && scope_set_pos(1, pos));
        snprintf(what, sizeof what, "stopped, %u mV/div", (unsigned)(zoom[i] / 1000));
        CHECK(shown(TB_1US, (double)w.col16 / 65536, w.trig, 200000.0 / zoom[i], pos, 20, what) == 299);
        level_drawn(zoom[i], pos, what);
        CHECK(item(OSCFMT_PKPK) == pk && item(OSCFMT_MAX) == mx && item(OSCFMT_RMS) == rms);  // the record's volts
    }
    CHECK(scope_set_vdiv_uv(1, 130000) && scope_set_vdiv_vernier(1, false));  // off: the nearest step
    struct scope_channel c;
    scope_channel(1, &c);
    CHECK(c.uv == 100000 && c.range == 3 && c.rec_range == 4 && c.rec_uv == 150000);
    scope_set_vdiv_vernier(1, true);

    // High resolution: a sum's gain leaves room for the most a fine V/div takes, 2.5, also at 8 us/div's fewest samples
    static const uint64_t ns[] = {8000, 10000, 20000, 50000};
    CHECK(scope_set_pos(1, 0) && scope_set_vdiv_uv(1, 21000));
    scope_set_trigger_uv(0);
    g = signal_at(21000, 0.06, 0);
    period = 2770;
    for (unsigned i = 0; i < 4; i++) {
        scope_run(true);
        CHECK(scope_set_acq(SCOPE_ACQ_HRES) && scope_set_timebase(timebase_of_ns(ns[i])));
        single();
        read_record();
        CHECK(fpga_read(0xD4) < 0xFFFF && shown(timebase_of_ns(ns[i]), (double)w.col16 / 65536, w.trig, g, 0, 0, "high resolution, 21 mV/div") > 200);
    }
    // Averages: the picture there is, at the new V/div at once; no new average
    scope_set_acq(SCOPE_ACQ_AVG);
    CHECK(scope_set_timebase(TB_5US));
    period = 277;
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    poll_ms(100);
    CHECK(scope_set_vdiv_uv(1, 30000) && fpga_read(0xD4) == lround(256 * 50 / 30.0));
    signal_at(30000, 0.06, 0);
    poll_ms(100);
    int top, bottom;
    rows_of(0, 298, &top, &bottom);
    printf("averages at 30 mV/div: rows %d-%d\n", top, bottom);
    CHECK(abs(top - (119 - 50)) <= 6 && abs(bottom - (119 + 50)) <= 6);
    // Roll: redrawn at the new gain, the ring goes on
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    CHECK(scope_set_timebase(22));
    poll_ms(400);
    uint32_t words = fpga_read(0x1E) | (uint32_t)fpga_read(0x1F) << 16;
    CHECK(scope_set_vdiv_uv(1, 40000) && fpga_read(0xD4) == 320);
    poll_ms(20);
    CHECK((fpga_read(0x1E) | (uint32_t)fpga_read(0x1F) << 16) >= words && words > 0);
    CHECK(scope_set_vdiv_vernier(1, false) && scope_set_range_ch(1, 4));
    scope_set_timebase(TB_5US);
    amp = 70, off = 0;
    poll_ms(400);
}

struct part {
    const char *name;
    void (*run)(void);
};
static const struct part parts[] = {{"zoom", zoom}, {"tref", tref}, {"move", move}, {"clipped", clipped}, {"formats", formats}, {"roll", roll}, {"sweep", sweep}, {"fine", fine}, {"fine_vdiv", fine_vdiv}, {"none_yet", none_yet}};
#define PARTS (sizeof parts / sizeof parts[0])

int main(int argc, char **argv) {
    unsigned ran = 0;
    boot();
    for (unsigned i = 0; i < PARTS; i++) {
        bool wanted = argc < 2;
        for (int k = 1; k < argc; k++) wanted = wanted || !strcmp(argv[k], parts[i].name);
        if (!wanted) continue;
        parts[i].run();
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS : (unsigned)argc - 1U) && gw_bus_errors() == 0);
    printf("%.1f ms model time\n", (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
