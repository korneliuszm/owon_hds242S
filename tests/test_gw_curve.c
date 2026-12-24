// The sin(x)/x curve under our gateware (docs/gateware-firmware.md "Interpolation"), on its Verilated core (gw_model.h):
// the 600 points, the panel and the firmware's own readout against the filter over the record read back, one and two
// channels, fine timebases and V/div, averages, segments, the record's ends; the readings of known sines and edges from
// 5 to 100 ns/div; the setting on and off, running and stopped; an image without it, which is driven as before.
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
#include "sinc.h"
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

static uint16_t lacks;  // the FEATURES bits an older image reads without: 0x800 the thin pen, 0xA00 INTERP too
static unsigned n_interp, n_ctrl, n_persist;  // writes of TRACE_INTERP, TRACE_CTRL, TRACE_PERSIST
static int interp = -1;                       // the last to TRACE_INTERP

uint16_t fpga_read(uint8_t index) { return index == 0x0F ? gw_read(index) & (uint16_t)~lacks : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (index == 0xDD) n_interp++, interp = value;
    n_ctrl += index == 0xD0;
    n_persist += index == 0xDC;
    gw_write(index, value);
}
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

// CH1, and CH2 half as large: a sine, or a square with Gaussian edges of `rise` ns from 10 to 90 %; period in ns
static double period = 50, amp = 80, rise;
static int half_b;  // interleaved, half B's zero, as the trims expect it

static double wave(double ns) {
    double p = fmod(ns, period) / period;
    if (rise <= 0) return sin(2 * M_PI * p);
    double v = -1;
    for (int k = -1; k <= 1; k++)  // each edge 2 erf's width from the next
        v += erf((p - k) * period / rise * 1.8124) - erf((p - k - 0.5) * period / rise * 1.8124);
    return v;
}

static uint8_t code(double v) { return (uint8_t)(int8_t)lround(v); }
static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double ns = (double)clock * 8;
    s->a_rise = s->a_fall = code(amp * wave(ns));
    s->b_rise = s->b_fall = code(sc.ch2.on ? amp / 2 * wave(ns) : amp * wave(ns + 4) + half_b);
}

static void poll_ms(unsigned ms) {  // of the MCU's, a pass each
    while (ms--) gw_run_us(gw_ms_ns() / 1000U), scope_poll();
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;
}

static void until_stopped(void) {
    uint64_t end = gw_time_ns() + 200000000U;
    while (!stopped() && gw_time_ns() < end) scope_poll();
    CHECK(stopped());
}

static void single(void) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    until_stopped();
}

static void run(void) {
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_run(true);
}

static void wait_drawn(void) {
    uint32_t f0 = gw_panel_frames();
    uint64_t end = gw_time_ns() + 200000000U;
    while ((!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 2) && gw_time_ns() < end) gw_run_us(200);
    CHECK(gw_time_ns() < end);
}

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    sc.ch1.range = sc.ch2.range = 4, sc.ch1.uv = sc.ch2.uv = 200000;  // 200 mV/div both: the attenuators stay as configured
    scope_init();
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    gw_adc_source(adc, NULL);
    fpga_write(0x02, 1);
    for (unsigned k = 0; k < 19200; k++) fpga_write(0x01, 0);
    fpga_write(0x02, 0);
    fpga_write(0xC2, 0xF800);
    fpga_write(0xC3, 0x07E0);
    fpga_write(0xCD, 0x0841);
    scope_set_trigger_uv(0);
}

static bool at_ns(uint32_t ns) { return scope_set_timebase(timebase_of_ns(ns)); }

static int8_t rec[2][65536];
static struct scope_window w;

static void read_record(void) {
    scope_window(&w);
    for (int ch = 1; ch <= (sc.ch2.on ? 2 : 1); ch++)
        for (uint32_t a = 0; a < w.len; a += DEEP_LEN) {
            unsigned n = w.len - a < DEEP_LEN ? w.len - a : DEEP_LEN;
            CHECK(deep_read_at(ch, rec[ch - 1] + a, a, n) == (int)n);
        }
}

// The 600 points by the doc's rules, from the record's values: a column spans the four values from its left edge on and
// the next column's first; outside the record there is none (0, 0). Lines instead where `lines`.
static void expect(int ch, bool lines, int8_t *pts) {
    const int8_t *r = rec[ch - 1];
    int64_t last = (int64_t)w.len - 1;
    int y[1201];
    bool in[1201];
    for (int j = 0; j <= 1200; j++) {
        int64_t at = w.start16 * 4 + (int64_t)j * w.col16 + (lines ? 0 : 2048), t = at >> 18;
        unsigned frac = (unsigned)(at >> 12) & 63U;
        in[j] = t >= 0 && (lines ? t <= last : t < last || (t == last && !frac));
        if (!in[j]) continue;
        int16_t p[SINC_POINTS];
        for (int i = 0; i < (int)SINC_POINTS; i++) {
            int64_t k = t - 7 + i;
            p[i] = (int16_t)(256 * r[k < 0 ? 0 : k > last ? last : k]);
        }
        int f256 = (int)((at >> 10) & 255);
        y[j] = lines ? p[7] + (((p[8] - p[7]) * f256) >> 8) : sinc_value(p, frac);
    }
    for (int c = 0; c < 300; c++) {
        int hi = -99999, lo = 99999;
        for (int j = 4 * c; j <= 4 * c + 4; j += lines ? 4 : 1)
            if (in[j]) hi = y[j] > hi ? y[j] : hi, lo = y[j] < lo ? y[j] : lo;
        if (lines)  // and the points within
            for (int64_t t = ((w.start16 + (int64_t)c * w.col16) >> 16) + 1; t <= (w.start16 + (int64_t)(c + 1) * w.col16) >> 16; t++)
                if (t >= 0 && t <= last) hi = r[t] * 256 > hi ? r[t] * 256 : hi, lo = r[t] * 256 < lo ? r[t] * 256 : lo;
        pts[2 * c] = hi < lo ? 0 : (int8_t)(hi >> 8);
        pts[2 * c + 1] = hi < lo ? 0 : (int8_t)(lo >> 8);
    }
}

// Columns of CH1 on the panel that don't show the points: the pen is three columns wide, a row wider each way,
// the thin one a column's own span
static unsigned off_panel(const int8_t *pts, double gain, int pos, int rec_pos) {
    const uint16_t *px = gw_panel_frame();
    unsigned bad = 0;
    int pen = scope_thin() ? 0 : 1;
    for (int c = 1; c < 299; c++) {
        int hi = -999, lo = 999;
        bool all = true;
        for (int k = c - pen; k <= c + pen; k++) {
            all = all && (pts[2 * k] || pts[2 * k + 1]);  // none there: 0, 0
            hi = pts[2 * k] > hi ? pts[2 * k] : hi, lo = pts[2 * k + 1] < lo ? pts[2 * k + 1] : lo;
        }
        if (!all) continue;
        double top = 119 - (hi + 1 - rec_pos) * gain - pos - 1 - pen, bottom = 119 - (lo - rec_pos) * gain - pos + 1 + pen;
        top = top > 217 ? 217 : top, bottom = bottom < 22 ? 22 : bottom;  // drawn along the edge
        bool seen = false, stray = false;
        for (int y = 20; y < 220; y++) {
            if (px[y * 320 + 12 + c] != 0xF800) continue;
            seen = true;
            stray = stray || y < floor(top) || y > ceil(bottom);
        }
        bad += stray || !seen;
    }
    return bad;
}

#define POINTS SCOPE_SCREEN_POINTS

// A stopped record at the view just set: the points before a pass shows it (the firmware's), from the pass (the
// gateware's) and by the rules, the same to the count; then the panel. exact: `rec` has the record's whole values
static void same(const char *what, bool exact, bool lines) {
    int8_t early[2][POINTS], pts[POINTS], want[POINTS];
    struct scope_channel c;
    int chs = sc.ch2.on ? 2 : 1;
    scope_channel(1, &c);
    scope_window(&w);
    CHECK(fpga_read(0xDD) == ((lines ? 0 : 1) | (scope_thin() ? 2 : 0)));
    for (int ch = 1; ch <= chs; ch++) CHECK(!(fpga_read(0xD0) & 0x40) && scope_read_screen(ch, early[ch - 1], POINTS) == (int)POINTS);
    wait_drawn();
    for (int ch = 1; ch <= chs; ch++) {
        CHECK(scope_read_screen(ch, pts, POINTS) == (int)POINTS);
        if (exact) expect(ch, lines, want);
        unsigned d = 0, e = 0;
        for (unsigned k = 0; k < POINTS; k++) d += early[ch - 1][k] != pts[k], e += exact && want[k] != pts[k];
        unsigned p = ch == 1 ? off_panel(pts, 200000.0 / c.uv, c.pos, c.rec_pos) : 0;
        printf("%s, CH%d: %.4f points a column, %u of 600 not as the pass, %u not as the filter, %u columns off the panel\n", what, ch,
               (double)w.col16 / 65536, d, e, p);
        CHECK(d == 0 && e == 0 && p == 0);
    }
}

static void back(void) {  // as boot left it
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_sinc(true);
    scope_set_thin(false);
    scope_set_display(2, false);
    scope_set_vdiv_vernier(1, false);
    scope_set_range_ch(1, 4);
    scope_set_pos(1, 0);
    scope_set_hoff(0);
    scope_set_vernier(false);
    period = 50, amp = 80, rise = 0, half_b = 0;
    run();
}

// One channel (250 MS/s) and two (125): a Single at 100 ns/div drawn at every scale up to 5 ns/div, panned, past the
// record's ends, at a fine V/div and moved, with lines
static void exact(void) {
    static const uint32_t ns[] = {80, 50, 35, 20, 13, 7, 5};
    scope_set_vernier(true);
    for (int two = 0; two < 2; two++) {
        char what[64];
        period = 47, amp = 80;  // no whole number of samples
        scope_set_display(2, two);
        scope_set_sweep(SCOPE_SWEEP_AUTO);
        CHECK(at_ns(100) && scope_set_hoff(0));
        single();
        read_record();
        CHECK(w.rate_hz == (two ? 125e6 : 250e6) && w.col16 == (two ? 32768 : 65536));  // at most a point a column
        for (unsigned k = 0; k < sizeof ns / sizeof ns[0]; k++) {
            CHECK(at_ns(ns[k]) && scope_set_hoff((int32_t)k * 37 - 100));
            snprintf(what, sizeof what, "%u ns/div", (unsigned)ns[k]);
            same(what, true, false);
        }
        CHECK(at_ns(20));
        for (int end = -1; end <= 1; end += 2) {
            scope_set_hoff(end * 1000000);
            same(end < 0 ? "20 ns/div at the record's start" : "20 ns/div at its end", true, false);
        }
        CHECK(scope_set_hoff(0) && scope_set_vdiv_vernier(1, true) && scope_set_vdiv_uv(1, 130000) && scope_set_pos(1, 20));
        same("130 mV/div at +20", true, false);
        CHECK(scope_set_sinc(false) && !scope_sinc());
        same("Linear", true, true);
        CHECK(at_ns(5));
        same("Linear, 5 ns/div", true, true);
        CHECK(at_ns(two ? 201 : 101) && fpga_read(0xDD) == 0 && scope_set_sinc(true));
        CHECK(fpga_read(0xDD) == 0);  // over a point a column: lines
        CHECK(at_ns(two ? 200 : 100) && fpga_read(0xDD) == 1);
        scope_set_vdiv_uv(1, 200000);
        scope_set_vdiv_vernier(1, false);
        scope_set_pos(1, 0);
        run();
    }
    back();
}

// The other formats: peak and high resolution are plain samples at these timebases, so curves; a record the divider
// thinned is drawn with lines however far it is zoomed; an average's sixteen bits; segments, one shown and all
static void formats(void) {
    scope_set_vernier(true);
    for (int m = 0; m < 2; m++) {
        CHECK(scope_set_acq(m ? SCOPE_ACQ_HRES : SCOPE_ACQ_PEAK) && at_ns(100));
        single();
        read_record();
        CHECK(!w.peak && at_ns(20));
        same(m ? "high resolution, 20 ns/div" : "peak, 20 ns/div", true, false);
        run();
    }
    period = 4700;
    CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE) && at_ns(100000));
    single();
    read_record();
    CHECK(w.rate_hz < 125e6 && at_ns(250));
    CHECK(w.rate_hz * 10e-9 < 1);
    same("100 us/div's record at 250 ns/div", true, true);
    run();

    period = 47, amp = 33.3;
    for (int two = 0; two < 2; two++) {
        scope_set_display(2, two);
        CHECK(scope_set_acq(SCOPE_ACQ_AVG) && at_ns(50));
        run();
        poll_ms(40);
        scope_run(false);
        until_stopped();
        CHECK(at_ns(20));
        same("an average, 20 ns/div", false, false);
        run();
    }
    scope_set_display(2, false);
    scope_set_acq(SCOPE_ACQ_SAMPLE);

    amp = 80;
    CHECK(scope_set_segments_n(2) && scope_set_segments(true) && at_ns(50));
    single();
    struct scope_segs s;
    scope_segs(&s);
    CHECK(s.held == 10);
    for (unsigned i = 1; i <= 7; i += 3) {
        CHECK(scope_segment_show(i, false) && at_ns(i == 4 ? 13 : 20));
        read_record();
        CHECK(scope_set_hoff(10 * (int32_t)i));
        same("a segment", true, false);
    }
    CHECK(scope_segment_show(5, true));  // all as one picture, the fifth last
    wait_drawn();
    read_record();
    int8_t pts[POINTS], want[POINTS];
    CHECK(scope_read_screen(1, pts, POINTS) == (int)POINTS);
    expect(1, false, want);
    CHECK(fpga_read(0xDD) == 1 && !memcmp(pts, want, sizeof pts));
    scope_set_segments(false);
    back();
}

// Running: periods, widths, edges and extremes of the curve in the signal's own units
static void readings(void) {
    static const struct {
        uint32_t ns;
        bool two;
        double period, rise;  // ns; rise 0: a sine
    } at[] = {{5, false, 20, 0},    {5, false, 25, 0},   {5, true, 25, 0},    {10, false, 50, 0},   {10, true, 50, 0},   {20, false, 25, 0},
              {20, true, 100, 0},   {50, false, 100, 0}, {50, true, 47, 0},   {100, false, 47, 0},  {100, true, 47, 0},  {5, false, 28, 6},
              {10, false, 50, 11},  {20, false, 100, 11}, {20, true, 100, 22}, {50, false, 200, 11}, {100, false, 400, 22}};
    scope_set_vernier(true);
    for (unsigned k = 0; k < sizeof at / sizeof at[0]; k++) {
        period = at[k].period, rise = at[k].rise, amp = 80;
        scope_set_display(2, at[k].two);
        CHECK(at_ns(at[k].ns));
        half_b = -(int8_t)(fpga_read(0x66) >> 8);
        run();
        poll_ms(40);
        CHECK(fpga_read(0xDD) == 1 && (fpga_read(0xD0) & 0x40));
        for (int ch = 1; ch <= 1 + at[k].two; ch++) {
            struct scope_meas m;
            scope_measure(ch, &m);
            double a = ch == 2 ? 40 : 80, gain = (int16_t)fpga_read((uint8_t)(0x63 + ch)) / 1024.0;
            double pt = 1e9 / m.rate_hz, per = m.periods ? pt * m.span / m.periods : 0;
            double pw = m.pw_n ? pt * m.pw_sum / m.pw_n : 0, nw = m.nw_n ? pt * m.nw_sum / m.nw_n : 0;
            double rt = m.rt_n ? pt * m.rt_sum / m.rt_n : 0, ft = m.ft_n ? pt * m.ft_sum / m.ft_n : 0;
            double want = rise > 0 ? rise : period * 0.2952;  // a sine's 10 to 90 %
            printf("%u ns/div, %d channels, CH%d, %s of %.0f ns: period %.2f, widths %.2f %.2f, edges %.2f %.2f of %.2f, swing %d of %.1f\n",
                   (unsigned)at[k].ns, 1 + at[k].two, ch, rise > 0 ? "square" : "sine", period, per, pw, nw, rt, ft, want, m.max - m.min,
                   2 * a * gain);
            CHECK(fabs(pt / (at[k].ns / 100.0) - 1) < 1e-6);
            CHECK(m.periods >= 1 && fabs(per - period) <= period * 0.004 + pt);
            if (m.periods >= 2 && period * 25 / at[k].ns <= 150) CHECK(fabs(m.scr_hz * period * 1e-9 - 1) < 0.012);
            CHECK(fabs(pw - period / 2) < period * 0.03 + pt && fabs(nw - period / 2) < period * 0.03 + pt);
            double off = fmax(0.6, fmax(3 * pt, 0.05 * want));  // the levels are whole counts: 0.05 near a sine's top
            CHECK(fabs(rt - want) <= off && fabs(ft - want) <= off);
            CHECK(fabs(m.max - m.min - 2 * a * gain) <= (rise > 0 && rise < 8 ? 12 : 4));  // 1.5 samples in the edge: it rings
        }
    }
    back();
}

static double period_read(void) {
    struct scope_meas m;
    scope_measure(1, &m);
    return m.periods ? 1e9 * m.span / m.periods / m.rate_hz : 0;
}

// The setting: applied at once, running and stopped, only where it changes the drawing; persistence starts again; what
// MEAS holds is read in its own unit all the while
static void setting(void) {
    period = 40;
    CHECK(scope_can_sinc() && scope_sinc() && at_ns(20));
    poll_ms(40);
    CHECK(interp == 1 && scope_set_persist(true));
    poll_ms(300);  // PERSIST_SETTLE_MS's own restart is over
    unsigned c = n_ctrl, p = n_persist, i = n_interp;
    CHECK(scope_set_sinc(true) && n_ctrl == c && n_persist == p && n_interp == i);  // no change
    for (int k = 0; k < 4; k++) {
        c = n_ctrl, p = n_persist;
        CHECK(scope_set_sinc(k & 1) && scope_sinc() == (k & 1) && interp == (k & 1) && n_ctrl > c && n_persist > p);
        double was = period_read();  // the old picture's set still
        bool shown = fpga_read(0xD0) & 0x40;
        poll_ms(40);
        double now = period_read();
        printf("%s: period %.2f ns before its picture (%d), %.2f in it\n", k & 1 ? "Sinc" : "Linear", was, shown, now);
        CHECK(!shown && fabs(was - 40) < 1.5 && fabs(now - 40) < 1.5);
    }
    // Another timebase with the curve on, the old picture's set still there: also right
    for (int k = 0; k < 4; k++) {
        CHECK(at_ns(k & 1 ? 20 : 50));
        double was = period_read();
        CHECK(fabs(was - 40) < 1.5);
        if (k > 1) poll_ms(40);  // else again before any picture
    }
    CHECK(at_ns(1000));  // 10 points a column: lines either way
    poll_ms(300);
    c = n_ctrl, p = n_persist;
    CHECK(interp == 0 && scope_set_sinc(false) && scope_set_sinc(true) && n_ctrl == c && n_persist == p);
    scope_set_persist(false);

    CHECK(at_ns(20));
    poll_ms(40);
    scope_run(false);  // the last frame's captures stay on the screen until the setting changes the drawing
    poll_ms(40);
    c = n_ctrl;
    CHECK(scope_set_sinc(true) && n_ctrl == c);
    read_record();
    CHECK(scope_set_sinc(false) && n_ctrl > c);
    same("stopped, to Linear", true, true);
    CHECK(fabs(period_read() - 40) < 1.5 && scope_set_sinc(true));
    same("stopped, to Sinc", true, false);
    CHECK(fabs(period_read() - 40) < 1.5);

    // The register's own state after the gateware lost it, and the setting kept over an init (gwfault.c's)
    CHECK(scope_set_sinc(false));
    scope_init();
    run();
    poll_ms(40);
    CHECK(at_ns(20) && !scope_sinc() && fpga_read(0xDD) == 0 && scope_set_sinc(true) && fpga_read(0xDD) == 1);
    back();
}

static unsigned lit(void) {  // CH1's pixels
    const uint16_t *px = gw_panel_frame();
    unsigned n = 0;
    for (int k = 0; k < 320 * 240; k++) n += px[k] == 0xF800;
    return n;
}

// Thin trace: at once, running and stopped, with the curve and lines; the picture, points and readings where they were;
// persistence starts again; kept over an init, and set aside under an image without FEATURES bit 11
static void thin(void) {
    period = 47;
    CHECK(scope_can_thin() && !scope_thin() && at_ns(20) && scope_set_persist(true));
    poll_ms(300);
    unsigned c = n_ctrl, p = n_persist;
    CHECK(scope_set_thin(false) && n_ctrl == c && n_persist == p);  // no change
    CHECK(scope_set_thin(true) && interp == 3 && n_ctrl > c && n_persist > p);
    CHECK(scope_set_thin(false) && interp == 1 && scope_set_persist(false));
    poll_ms(40);
    scope_run(false);
    poll_ms(40);
    read_record();
    CHECK(scope_set_sinc(false));
    same("wide, Linear", true, true);
    unsigned wide = lit();
    CHECK(scope_set_thin(true));
    same("thin, Linear", true, true);
    unsigned slim = lit();
    CHECK(scope_set_sinc(true));
    same("thin, Sinc", true, false);
    printf("CH1's pixels: %u wide, %u thin\n", wide, slim);
    CHECK(slim >= 298 && slim + 2 * 290 < wide && fabs(period_read() - 47) < 1.5);
    amp = 0;  // a flat line, two channels (with one, the ADC's halves differ by their trims): one row
    scope_set_display(2, true);
    run();
    poll_ms(300);  // Auto's own trigger
    CHECK(lit() >= 298 && lit() <= 300);
    lacks = 0x800;
    scope_init();
    run();
    CHECK(!scope_can_thin() && !scope_set_thin(false) && at_ns(20) && fpga_read(0xDD) == 1);
    lacks = 0;
    scope_init();
    run();
    CHECK(scope_can_thin() && scope_thin() && at_ns(20) && fpga_read(0xDD) == 3);
    back();
}

// An image without FEATURES bit 9: lines, as before; the setting is refused and its register never written
static void without(void) {
    CHECK(!scope_can_thin() && !scope_set_thin(true) && !scope_thin());
    CHECK(!scope_can_sinc() && !scope_set_sinc(false) && !scope_set_sinc(true) && scope_sinc() && n_interp == 0);
    period = 47;
    scope_set_vernier(true);
    CHECK(at_ns(100));
    single();
    read_record();
    static const uint32_t ns[] = {50, 13, 5};
    for (unsigned k = 0; k < 3; k++) {
        CHECK(at_ns(ns[k]) && scope_set_hoff((int32_t)k * 20));
        same("without the bit", true, true);
        struct scope_meas m;
        scope_measure(1, &m);
        CHECK(m.rate_hz == 250e6);
    }
    CHECK(n_interp == 0);
    back();
}

struct part {
    const char *name;
    void (*run)(void);
};
static const struct part parts[] = {{"exact", exact}, {"formats", formats}, {"readings", readings}, {"setting", setting}, {"thin", thin}, {"without", without}};
#define PARTS (sizeof parts / sizeof parts[0])

int main(int argc, char **argv) {  // the parts named, "without" alone; all but that one without a name
    unsigned ran = 0;
    lacks = argc == 2 && !strcmp(argv[1], "without") ? 0xA00 : 0;
    boot();
    for (unsigned i = 0; i < PARTS; i++) {
        bool wanted = argc < 2 && parts[i].run != without;
        for (int k = 1; k < argc; k++) wanted = wanted || !strcmp(argv[k], parts[i].name);
        if (!wanted) continue;
        parts[i].run();
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS - 1U : (unsigned)argc - 1U) && gw_bus_errors() == 0);
    printf("%.1f ms model time\n", (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
