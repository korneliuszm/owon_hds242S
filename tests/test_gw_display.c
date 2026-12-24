// The display under our gateware (docs/gateware-firmware.md step 4), on its Verilated core (gw_model.h): the scope
// screen's frame (ui_scope_draw through frame.c) over the FPGA's traces, read off the panel. The trigger marker on the
// trace's trigger crossing at 5 us and 5 ns/div; time cursors placed by scope_display on the trace's samples, also
// with the trigger delayed off the screen; the record map; roll's view after the ring's end; the generator's group
// opened and shut by gen.c, with its table on the DAC's pins.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "frame.h"
#include "gen.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "lcd.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "sinc.h"
#include "ui/gfx.h"
#include "ui/scope_screen.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's and gen.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// Every write, for the generator's order: (index << 16) | value
static uint32_t wlog[64];
static unsigned n_wlog;
static bool logging;

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (logging && n_wlog < 64 && index != 0x84) wlog[n_wlog++] = (uint32_t)index << 16 | value;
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

// lcd.c's frame port, as fpga.c's pointer writes it: register 1 between LCD_WRITE 1 and 0
void lcd_frame_begin(void) { gw_write(0x02, 1); }
void lcd_frame_end(void) { gw_write(0x02, 0); }
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) {
    for (unsigned i = 0; i + 1 < bytes; i += 2) gw_write(0x01, (uint16_t)(rows[i] | rows[i + 1] << 8));
}

// ---- the ADC's stream: CH1 a sine, CH2 nothing ----

static double period = 1000, amp = 50, phase = 0;  // clocks, counts: rows 69-169 on the panel

static int8_t sample_at(int k, double t) {
    (void)k;
    return (int8_t)lround(amp * sin(2 * M_PI * (fmod(t, period) + phase) / period));
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    static struct gw_memo memo;
    (void)user;
    s->a_rise = s->a_fall = (uint8_t)gw_memo_at(&memo, period, amp, phase, 0, sample_at, 0, (double)clock);
    s->b_rise = s->b_fall = 0;
}

// ---- the screen: the app's view of the marks (scope_ui.c's fill), drawn with frame.c ----

static ui_scope_view_t view;
static void paint(void) { ui_scope_draw(&view, NULL); }

#define CH1_RGB 0xFF20U   // gfx_palette's C2: the CH1 trace and the trigger marker
#define PINK_RGB 0xF396U  // CC: the cursors

static int level_now(void) { return (int8_t)(fpga_read(0x31) & 0xFF); }

// The marks as scope_ui.c sets them from scope_display; the time cursors at columns c1, c2 (-1: none)
static void draw_screen(const struct scope_display *d, int c1, int c2, bool rolling) {
    memset(&view, 0, sizeof view);
    view.trig_hidden = rolling;
    view.running = false;
    view.state = "STOP";
    view.trig_ch = 1;
    view.trig_y = (int16_t)level_now();
    view.trig_x = (int16_t)(d->trig_x < -400 ? -400 : d->trig_x > 400 ? 400 : d->trig_x);
    view.ch[0].on = true;
    if (d->map_len && d->map_len <= UINT16_MAX) {
        view.map_len = (uint16_t)d->map_len;
        view.map_start = d->map_start;
        view.map_span = d->map_span;
        view.map_trig = d->map_trig;
    }
    if (c1 >= 0) {
        view.cursors = true;
        view.cur_axis = 1;  // the voltage lines selected: the time lines dotted, the trace between their dots
        view.cur_ch = 1;
        view.cur_x[0] = (int16_t)c1;
        view.cur_x[1] = (int16_t)c2;
        view.cur_y[0] = -90;
        view.cur_y[1] = -95;
        view.cur_s_per_col = d->s_per_col;
        view.cur_v_per_count = 0.008f;
    }
    frame_send(paint);
    uint32_t f0 = gw_panel_frames();
    while (gw_panel_frames() < f0 + 2) gw_run_us(50);  // a whole panel frame after the last word
}

// Until the record's own pass is on the panel
static void wait_drawn(void) {
    scope_poll();
    uint32_t f0 = gw_panel_frames();
    while (!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 2) gw_run_us(200);
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;
}

static void poll_until(bool (*done)(void), uint32_t limit_ms) {
    uint64_t end = gw_time_ns() + (uint64_t)limit_ms * gw_ms_ns();
    while (!done() && gw_time_ns() < end) scope_poll();
}

// ---- reading the panel ----

// CH1's trace in column x: the middle of its pixels' rows 24-174, above the cursors' strip (the cursors' dots left
// out); -1 none
static double trace_mid(const uint16_t *px, int x) {
    int top = -1, bottom = -1;
    for (int y = 24; y < 175; y++) {
        if (px[y * 320 + x] != CH1_RGB) continue;
        top = top < 0 ? y : top;
        bottom = y;
    }
    return top < 0 ? -1 : (top + bottom) / 2.0;
}

// The trace's rising crossing of row y nearest x0, to a fraction of a pixel; -1000 none within 30 pixels
static double crossing(const uint16_t *px, double y, double x0) {
    double best = -1000;
    for (int x = 13; x < 311; x++) {
        double a = trace_mid(px, x - 1), b = trace_mid(px, x);
        if (a < 0 || b < 0 || !(a >= y && b < y)) continue;
        double at = x - 1 + (a - y) / (a - b);
        if (fabs(at - x0) < fabs(best - x0)) best = at;
    }
    return fabs(best - x0) <= 30 ? best : -1000;
}

// The trigger marker's apex: the one CH1 pixel in row 23 with three in row 22 (a cursor's dot may cover one); -1 none
static int marker_x(const uint16_t *px) {
    int found = -1;
    const uint16_t *r23 = px + 23 * 320, *r22 = px + 22 * 320;
    for (int x = 14; x < 307; x++) {
        bool l = r22[x - 1] == CH1_RGB || r22[x - 1] == PINK_RGB, r = r22[x + 1] == CH1_RGB || r22[x + 1] == PINK_RGB;
        if (r23[x] == CH1_RGB && r23[x - 1] != CH1_RGB && r23[x + 1] != CH1_RGB && r22[x] == CH1_RGB && l && r)
            found = found < 0 ? x : -2;
    }
    return found;
}

// A time cursor's dotted line at x: pink every third row from the grid's top
static bool cursor_at(const uint16_t *px, int x) {
    unsigned n = 0;
    for (int y = UI_GRID_Y; y < UI_GRID_Y + 200; y++) n += px[y * 320 + x] == PINK_RGB;
    return n >= 50;
}

// ---- the record's rising zero crossings, as the cursors' targets ----

static int8_t rec[DEEP_LEN];

// Where the trace crosses 0 between values k and k + 1: a straight line, or at a value a column or less the curve
static double cross_at(int k, bool curve) {
    double a = rec[k], b = rec[k + 1], at = k, wide = 1;
    for (unsigned s = 1; curve && s <= SINC_STEPS; s++) {
        int16_t p[SINC_POINTS];
        for (int i = 0; i < (int)SINC_POINTS; i++) p[i] = (int16_t)(256 * rec[k - SINC_BEFORE + i]);
        b = s < SINC_STEPS ? sinc_value(p, s) / 256.0 : rec[k + 1];
        at = k + (s - 1.0) / SINC_STEPS, wide = 1.0 / SINC_STEPS;
        if (b >= 0) break;
        a = b;
    }
    return at + wide * a / (a - b);
}

// The first rising crossing of 0 at or after value k0, fractional; -1 none
static double rec_rise(double k0, bool curve) {
    for (int k = k0 < 0 ? 1 : (int)ceil(k0) + 1; k < (int)DEEP_LEN; k++)
        if (rec[k - 1] < 0 && rec[k] >= 0) return cross_at(k - 1, curve);
    return -1;
}

// Opening: the OPEN write with bit 4, then gen_init's (90 = 0, B8 = 1, 54, 5B, 56, the 0 V code) before the output goes on
static bool opened_with_init(void) {
    unsigned i = 0;
    while (i < n_wlog && !(wlog[i] >> 16 == 0x0D && (wlog[i] & 0x10))) i++;
    static const uint8_t init[] = {0x90, 0xB8, 0x54, 0x5B, 0x56, 0x57};
    for (unsigned j = 0; j < 6; j++)
        if (++i >= n_wlog || wlog[i] >> 16 != init[j]) return false;
    return (wlog[i - 5] & 0xFFFF) == 0 && (wlog[i - 4] & 0xFFFF) == 1 && (wlog[i] & 0xFFFF) == 0x1B0B;
}

// Output off: the group open, the DAC at its middle, E6 high and 54 and 56 at the 0 V codes, as stock leaves them
static bool gen_rests(void) {
    struct gw_pins p;
    gw_run_clocks(16);
    gw_get_pins(&p);
    return fpga_read(0x0D) == 0x1E && !fpga_read(0x90) && p.dac == 0x2000 && p.gen_off && fpga_read(0x54) == 0x0A8C &&
           fpga_read(0x56) == 0x1B0B;
}

static void lock_group(void) { fpga_write(0x0D, 0x0E); }

// ---- tests ----

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    sc.ch1.range = 4, sc.ch1.uv = 200000;  // 200 mV/div: no attenuator to move
    sc.ch2.range = 4, sc.ch2.uv = 200000;
    scope_init();
    scope_set_depth(8000);  // a set length: the timebases' own rates, which this test computes with
    CHECK(scope_hw == &scope_hw_fh);
    gen_set_group(scope_gen_group());
    n_wlog = 0;
    logging = true;
    gen_init();  // opens the generator's group, then stock's off: 90 = 0, B8 = 1, 56 at 0 V
    logging = false;
    CHECK(opened_with_init() && gen_rests());
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    frame_init(NULL);
    for (unsigned i = 0; i < 13; i++) fpga_write((uint8_t)(0xC0 + i), gfx_palette[i]);
    fpga_write(0xCD, GFX_PALETTE_CD);
    gw_adc_source(adc, NULL);
}

// One stopped record of the sine at a timebase and position; the screen drawn with the marks, the time cursors on two
// rising crossings of the record (one period apart) as scope_display places them. value_ns: a record value's time.
// pan: stopped, the record panned to that position (INT32_MIN: none).
static void case_run(unsigned tb, int32_t h, int32_t pan, double value_ns, const char *what) {
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // running: positions are set only then
    scope_set_timebase(tb);
    scope_set_hoff(h);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(stopped, 50);
    CHECK(stopped());
    if (pan != INT32_MIN) CHECK(scope_set_hoff(pan) && !scope_hoff_pending());  // a stopped pan, at once
    h = scope_hoff_shown();
    wait_drawn();
    CHECK(deep_read(1, rec, DEEP_LEN) == (int)DEEP_LEN);
    struct scope_window w;
    scope_window(&w);
    struct scope_display d;
    scope_display(&d);

    // value k sits at x 160 + trig_x + its time from the trigger in columns
    double per_col = d.s_per_col * 1e9 / value_ns;  // values a column
    double x_of_k0 = 160 + d.trig_x - w.trig / per_col;
    double per_period = period * 8 / value_ns;  // values a period of the sine
    bool curve = scope_sinc() && per_col <= 1 && value_ns <= 8;
    double k1 = rec_rise((60 - x_of_k0) * per_col, curve), k2 = k1 >= 0 ? rec_rise(k1 + per_period / 2, curve) : -1;
    double x1 = x_of_k0 + k1 / per_col, x2 = x_of_k0 + k2 / per_col;
    int c1 = (int)lround(x1) - UI_GRID_X, c2 = (int)lround(x2) - UI_GRID_X;
    bool on_screen = k1 >= 0 && k2 >= 0 && c1 >= 2 && c2 <= 298;
    CHECK(on_screen);
    draw_screen(&d, on_screen ? c1 : -1, c2, false);
    const uint16_t *px = gw_panel_frame();
    if (getenv("GW_PPM")) {
        char name[256];
        snprintf(name, sizeof name, "%s-%u-%ld.ppm", getenv("GW_PPM"), tb, (long)h);
        FILE *f = fopen(name, "wb");
        fprintf(f, "P6 320 240 255\n");
        for (unsigned k = 0; k < 320 * 240; k++) {
            unsigned char rgb[3] = {(unsigned char)((px[k] >> 11) << 3), (unsigned char)(((px[k] >> 5) & 63) << 2),
                                    (unsigned char)((px[k] & 31) << 3)};
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }

    // The marker: on the screen, its apex where the trace crosses the trigger level rising; else an arrow at that edge
    int mx = marker_x(px);
    double yl = 119 - level_now(), xt = crossing(px, yl, 160 + d.trig_x);
    if (d.trig_x >= -146 && d.trig_x <= 146) {
        printf("%s: marker at x %d (trig_x %ld), the trace crosses the level at %.2f\n", what, mx, (long)d.trig_x, xt);
        CHECK(mx == 160 + d.trig_x && fabs(xt - mx) <= 1.0);
    } else {
        int edge = d.trig_x < 0 ? UI_GRID_X : UI_GRID_X + UI_GRID_W - 1;
        printf("%s: trigger off the screen (trig_x %ld): no marker, the arrow at x %d\n", what, (long)d.trig_x, edge);
        CHECK(mx == -1 && px[23 * 320 + edge] == CH1_RGB && d.trig_x == -h);
    }

    // The cursors: drawn at x1 and x2, the trace's crossings of row 119 there within a pixel; dT one period
    if (on_screen) {
        double t1 = crossing(px, 119, x1), t2 = crossing(px, 119, x2);
        double dt = (c2 - c1) * (double)d.s_per_col;
        printf("  cursors at x %d, %d (record %.2f, %.2f): the trace crosses at %.2f, %.2f; dT %.3f us\n",
               c1 + UI_GRID_X, c2 + UI_GRID_X, x1, x2, t1, t2, dt * 1e6);
        CHECK(cursor_at(px, c1 + UI_GRID_X) && cursor_at(px, c2 + UI_GRID_X));
        CHECK(fabs(t1 - x1) <= 1.0 && fabs(t2 - x2) <= 1.0);
        CHECK(fabs(dt - period * 8e-9) <= d.s_per_col);
    }

    // The map: the screen's window as the view's columns, the measured trigger in it
    double start = w.trig - (148.5 - h) * per_col;
    printf("  map: start %ld (view %.1f), span %ld (%.1f), trigger %ld (%.2f)\n", (long)d.map_start, start,
           (long)d.map_span, 300 * per_col, (long)d.map_trig, w.trig);
    CHECK(d.map_len == DEEP_LEN && fabs(d.map_start - start) <= 1 && fabs(d.map_span - 300 * per_col) <= 1);
    CHECK(w.trig >= 0 ? d.map_trig == (int32_t)w.trig : d.map_trig == -1);
}

static void marks(void) {
    period = 1000;  // 40 columns at 5 us/div
    amp = 50;
    scope_set_display(2, true);
    scope_set_trigger_uv(64800);  // 8 counts at 200 mV/div
    CHECK(level_now() == 8);
    const int32_t none = INT32_MIN;
    case_run(9, 0, none, 8, "5 us/div");
    case_run(9, 40, none, 8, "5 us/div, h 40");
    case_run(9, 0, -70, 8, "5 us/div, stopped and panned to h -70");
    case_run(9, 3000, none, 8, "5 us/div, h 3000 (71,000 words of delay)");
    period = 100;  // 40 columns at 500 ns/div, 2.5 values a column (stock's 1E: 3)
    case_run(6, 0, none, 8, "500 ns/div");
    period = 3;  // 120 columns at 5 ns/div
    phase = 0.4;
    case_run(0, 0, none, 8, "5 ns/div");
    case_run(0, -60, none, 8, "5 ns/div, h -60");
    scope_set_hoff(0);
}

// Roll, stopped after the ring's end (a short divider written behind the backend to get there quickly): the newest
// value at the right edge and the older ones before it across the ring's end, every column drawn. The record read runs
// across the ring's end in order.
static void roll(void) {
    period = 4000;
    amp = 50;
    scope_set_display(2, true);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(22);  // 100 ms/div: rolling, 20 values a column
    scope_poll();
    CHECK(fpga_read(0x11) & 0x40);
    fpga_write(0x12, 4);  // DIV 4: the 32,768-word ring in 1 ms
    fpga_write(0x13, 0);
    fpga_write(0x10, 1);
    uint32_t c = 0;
    while (c < 32768 + 3000) {
        scope_poll();
        c = fpga_read(0x1E) | (uint32_t)fpga_read(0x1F) << 16;
    }
    scope_run(false);
    c = fpga_read(0x1E);
    c |= (uint32_t)fpga_read(0x1F) << 16;
    uint32_t w = c % 32768;
    CHECK(w < 5800);  // the ring's start on the screen
    wait_drawn();
    struct scope_display d;
    scope_display(&d);
    CHECK(d.map_len == 0);  // no map, as stock's
    draw_screen(&d, -1, -1, true);
    const uint16_t *px = gw_panel_frame();
    int first = -1, missing = 0;
    for (int x = 12; x < 311; x++) {
        bool seen = false;
        for (int y = 24; y < 175; y++) seen = seen || px[y * 320 + x] == CH1_RGB;
        if (seen && first < 0) first = x;
        missing += first >= 0 && !seen;
    }
    int end = 12 + (int)((6000 - w) / 20);  // the column holding the ring's word 0
    printf("roll after the ring's end: %lu words written, the newest at ring address %lu; the trace from x %d "
           "across the ring's end at x %d to the right edge, %d columns missing\n",
           (unsigned long)c, (unsigned long)w, first, end, missing);
    CHECK(end > 13 && first <= 13 && missing == 0);

    // The newest 8000 values, across the ring's end: the sine sampled every 4 clocks, without a step or a flat stretch
    CHECK(deep_read(1, rec, DEEP_LEN) == (int)DEEP_LEN);
    unsigned jumps = 0, flat = 0;
    for (unsigned k = 1; k < DEEP_LEN; k++) jumps += abs(rec[k] - rec[k - 1]) > 2;  // 0.32 counts a value at most
    for (unsigned k = 0; k + 1000 <= DEEP_LEN; k += 500) {  // a period is 1000 values
        int hi = -200, lo = 200;
        for (unsigned i = k; i < k + 1000; i++) {
            hi = rec[i] > hi ? rec[i] : hi;
            lo = rec[i] < lo ? rec[i] : lo;
        }
        flat += hi - lo < 80;
    }
    printf("  the record over the ring's end: %u steps, %u periods without the full swing\n", jumps, flat);
    CHECK(jumps == 0 && flat == 0);
    scope_set_timebase(9);
    scope_run(true);
}

// gen.c's sine table as loaded (load_sine), and the DAC's code for entry s (docs/gateware-registers.md)
static uint16_t sine_entry[8192];
static void sine_table(void) {
    const double c = 0.99999970586288223, s = 7.6699031874270453e-4;
    double x = 1.0, y = 0.0;
    for (int i = 0; i < 8192; i++) {
        int v = (int)(8192.0 - 8191.0 * y + 0.5);
        sine_entry[i] = (uint16_t)(v < 0 ? 0 : v > 0x3FFF ? 0x3FFF : v);
        double nx = x * c - y * s, ny = x * s + y * c;
        x = nx;
        y = ny;
        if ((i & 1023) == 1023) {
            double r = 1.5 - 0.5 * (x * x + y * y);
            x *= r;
            y *= r;
        }
    }
}
static uint16_t code_of(uint16_t s, uint16_t a) {
    return (uint16_t)(((uint32_t)s * a / 65536 + (0xFFFFU - a) / 8) & 0x3FFF);
}

static uint16_t dac_run[8192];
static void sample_dac(unsigned n) {
    for (unsigned k = 0; k < n; k++) {
        gw_run_clocks(1);
        struct gw_pins p;
        gw_get_pins(&p);
        dac_run[k] = p.dac;
    }
}

// The run of N codes is the table's entries one a clock from some entry on (the step is 2^35)
static bool plays(const uint16_t *table, unsigned n, uint16_t a) {
    for (unsigned e = 0; e < 8192; e++) {
        unsigned k = 0;
        while (k < n && dac_run[k] == code_of(table[(e + k) % 8192], a)) k++;
        if (k == n) return true;
    }
    return false;
}

static void generator(void) {
    sine_table();
    CHECK(gen_set_freq(125e6 / 8192));  // step 2^35: an entry a clock
    struct gw_pins p;
    for (int round = 0; round < 2; round++) {
        n_wlog = 0;
        logging = true;
        if (round) lock_group();
        gen_output(true);
        logging = false;
        uint16_t a = fpga_read(0x5B);
        gw_run_clocks(64);
        sample_dac(256);
        gw_get_pins(&p);
        printf("generator on (%d): OPEN %02X, GEN_ON %u, AMP %04X, 54 %04X, 56 %04X, E6 %u\n", round, fpga_read(0x0D),
               fpga_read(0x90), a, fpga_read(0x54), fpga_read(0x56), p.gen_off);
        CHECK((fpga_read(0x0D) & 0x10) && opened_with_init() == (round == 1));
        CHECK(fpga_read(0x90) == 1 && !p.gen_off && fpga_read(0x54) == 0x0A8C && fpga_read(0x56) == 0x1B0B);
        CHECK(plays(sine_entry, 256, a));
        gen_output(false);
        gw_run_clocks(16);
        gw_get_pins(&p);
        printf("  off: OPEN %02X, DAC %04X, E6 %u, 54 %04X, 56 %04X\n", fpga_read(0x0D), p.dac, p.gen_off,
               fpga_read(0x54), fpga_read(0x56));
        CHECK(gen_rests());
    }
    // A shape loaded while a lock has shut the group is dropped by the gateware: the next opening writes its table
    lock_group();
    CHECK(gen_load(GEN_SQUARE, false) && fpga_read(0x0D) == 0x0E);
    gen_output(true);
    uint16_t a = fpga_read(0x5B), hi = code_of(0x3FFF, a), lo = code_of(0, a);
    gw_run_clocks(64);
    sample_dac(8192);
    unsigned n_hi = 0, n_lo = 0;
    for (unsigned k = 0; k < 8192; k++) {
        n_hi += dac_run[k] == hi;
        n_lo += dac_run[k] == lo;
    }
    printf("square after a load while shut: %u high, %u low of 8192\n", n_hi, n_lo);
    CHECK(n_hi > 4000 && n_lo > 4000 && fpga_read(0x8B) == 3);
    gen_output(false);
    CHECK(gen_rests());
}

int main(void) {
    boot();
    marks();
    roll();
    generator();
    CHECK(gw_bus_errors() == 0);
    printf("%llu clocks (%.2f ms model time)\n", (unsigned long long)gw_clocks(), (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
