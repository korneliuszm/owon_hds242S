// The reference waveforms under our gateware (docs/gateware-firmware.md "References"), on its Verilated core: R1 saved
// from a stopped record and R2 from a running one through refs_app.c and the backend's screen readout; R1-R3 shown, the
// first two in the gateware's slots and R3 by the MCU, read off the panel: violet exactly where the screen's own line
// (ui_scope_ref_line) puts each, over the live trace and under the MCU's frame (a cursor's dots); Follow at another
// V/div; cleared, the slots moved on; all hidden; a wrong word put into a slot's load must show, in its column only;
// with the trace layer off (a Single armed) all three on the MCU's frame, and no stale slot when the layer returns; a
// load whose points can't be read (an erase runs) left out, and loaded once they can.
// refs.c's flash is replaced by RAM here (tests/test_refs.c covers it).
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "frame.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "lcd.h"
#include "refs.h"
#include "refs_app.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "ui/gfx.h"
#include "ui/scope_screen.h"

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

#define R_REF_SHOW 0xD9U
#define R_REF_DATA 0xDBU

static unsigned ref_data_writes, fault_at;  // REF_DATA writes counted; the one to put wrong (0 none)

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (index == R_REF_DATA && ++ref_data_writes == fault_at) value ^= 0x0800U;  // its top row 8 off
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

void lcd_frame_begin(void) { gw_write(0x02, 1); }
void lcd_frame_end(void) { gw_write(0x02, 0); }
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) {
    for (unsigned i = 0; i + 1 < bytes; i += 2) gw_write(0x01, (uint16_t)(rows[i] | rows[i + 1] << 8));
}

// ---- refs.h over RAM ----

static int8_t store[REF_SLOTS][REF_POINTS];
static struct ref_info store_info[REF_SLOTS];
static bool held[REF_SLOTS];
static uint32_t sig = 1;
static bool read_fails;  // an erase runs: no reference can be read

bool refs_valid(unsigned n) { return n < REF_SLOTS && held[n]; }

bool refs_info(unsigned n, struct ref_info *i) {
    if (!refs_valid(n)) return false;
    *i = store_info[n];
    return true;
}

enum ref_result refs_save(unsigned n, const struct ref_info *i, const int8_t *pts) {
    memcpy(store[n], pts, REF_POINTS);
    store_info[n] = *i;
    store_info[n].seq = ++sig;
    held[n] = true;
    return REF_OK;
}

enum ref_result refs_clear(unsigned n) {
    held[n] = false;
    sig++;
    return REF_OK;
}

bool refs_read(unsigned n, unsigned off, int8_t *buf, unsigned len) {
    if (read_fails || !refs_valid(n) || off + len > REF_POINTS) return false;
    memcpy(buf, store[n] + off, len);
    return true;
}

uint32_t refs_signature(void) { return sig; }

// ---- the ADC: CH1 a sine ----

static double period = 1000, amp = 50;

static int8_t sample_at(int k, double t) {
    (void)k;
    return (int8_t)lround(amp * sin(2 * M_PI * fmod(t, period) / period));
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    static struct gw_memo memo;
    (void)user;
    s->a_rise = s->a_fall = (uint8_t)gw_memo_at(&memo, period, amp, 0, 0, sample_at, 0, (double)clock);
    s->b_rise = s->b_fall = 0;
}

// ---- the screen ----

#define CH1_RGB 0xFF20U  // gfx_palette's C2
#define PINK_RGB 0xF396U
static uint16_t violet;  // CB, the MCU's references and the gateware's slots

static ui_scope_view_t view;
static void paint(void) { ui_scope_draw(&view, NULL); }

// The view as scope_ui.c fills it, the references as its fill sets them; cursor: a time cursor's column, -1 none
static void draw(int cursor) {
    memset(&view, 0, sizeof view);
    view.running = false;
    view.state = "STOP";
    view.trig_ch = 1;
    view.trig_hidden = true;
    view.ch[0].on = true;
    view.refs = refs_app_mask();
    view.ref_sig = refs_signature();
    for (unsigned n = 0; n < UI_SCOPE_REFS; n++) refs_app_scale(n, &view.ref_gain[n], &view.ref_from[n], &view.ref_to[n]);
    refs_app_layer(&view);
    if (cursor >= 0) {
        view.cursors = true;
        view.cur_axis = 1;  // the time lines dotted
        view.cur_ch = 1;
        view.cur_x[0] = view.cur_x[1] = (int16_t)cursor;
        view.cur_y[0] = view.cur_y[1] = -95;
        view.cur_s_per_col = 2e-7f;
        view.cur_v_per_count = 0.008f;
    }
    frame_send(paint);
    uint32_t f0 = gw_panel_frames();
    while (gw_panel_frames() < f0 + 2) gw_run_us(50);
}

// Where the screen's own line puts each shown reference: rows a column, top > bottom none
static int16_t want_top[320], want_bot[320];

static void want_col(void *user, int c, int y0, int y1) {
    (void)user;
    int x = UI_TRACE_X0 + c;
    if (x < 320) {
        want_top[x] = (int16_t)(want_top[x] > y0 ? y0 : want_top[x]);  // two references in a column: drawn apart
        want_bot[x] = (int16_t)(want_bot[x] < y1 ? y1 : want_bot[x]);
    }
}

// Violet in the grid (but the tags' columns and the marker rows) against the references in MASK (want: where they
// are): pixels that differ, the first and last one's x (-1 none); pink ones left out when SKIP_PINK
#define X_FROM (UI_GRID_X + 1)
#define X_TO 294  // left of the tags
#define Y_FROM 24
#define Y_TO 219
static uint8_t want[240][320];
static unsigned compare(unsigned mask, int *first_x, int *last_x, bool skip_pink) {
    const uint16_t *px = gw_panel_frame();
    for (int y = Y_FROM; y <= Y_TO; y++)
        for (int x = X_FROM; x <= X_TO; x++) want[y][x] = 0;
    for (unsigned n = 0; n < UI_SCOPE_REFS; n++) {
        if (!(mask >> n & 1U)) continue;
        for (unsigned k = 0; k < 320; k++) want_top[k] = 1000, want_bot[k] = -1000;
        int mid;
        CHECK(ui_scope_ref_line(&view, n, want_col, NULL, &mid));
        for (int x = X_FROM; x <= X_TO; x++)
            for (int y = want_top[x] < Y_FROM ? Y_FROM : want_top[x]; y <= want_bot[x] && y <= Y_TO; y++) want[y][x] = 1;
    }
    unsigned bad = 0;
    *first_x = *last_x = -1;
    for (int y = Y_FROM; y <= Y_TO; y++) {
        for (int x = X_FROM; x <= X_TO; x++) {
            uint16_t p = px[y * 320 + x];
            if (skip_pink && p == PINK_RGB) continue;
            if ((p == violet) != want[y][x]) {
                if (bad++ == 0) *first_x = x;
                *last_x = x;
            }
        }
    }
    return bad;
}

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    sc.ch1.range = 4, sc.ch1.uv = 200000;  // 200 mV/div: no attenuator to move
    sc.ch2.range = 4, sc.ch2.uv = 200000;
    scope_init();
    scope_set_depth(8000);  // a set length: the timebases' own rates, which this test computes with
    CHECK(scope_hw == &scope_hw_fh && scope_ref_slots() == 2);
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    frame_init(NULL);
    for (unsigned i = 0; i < 13; i++) fpga_write((uint8_t)(0xC0 + i), gfx_palette[i]);
    fpga_write(0xCD, GFX_PALETTE_CD);
    violet = gfx_palette[UI_VIOLET - 3];
    ui_scope_ref_reader(refs_read);
    refs_app_layer_forget();
    gw_adc_source(adc, NULL);
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;
}

static void wait_drawn(void) {
    scope_poll();
    uint32_t f0 = gw_panel_frames();
    while (!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 2) gw_run_us(200);
}

// A saved reference's extremes: the sine's peaks after the vertical trim (VRT_TRIM_A, rounded down), within a count
static bool spans_sine(unsigned n) {
    int hi = -200, lo = 200, trim = fpga_read(0x64);
    for (unsigned k = 0; k < REF_POINTS; k++) {
        hi = store[n][k] > hi ? store[n][k] : hi;
        lo = store[n][k] < lo ? store[n][k] : lo;
    }
    int want_hi = (int)floor(amp * trim / 1024), want_lo = (int)floor(-amp * trim / 1024);
    printf("  R%u: %d to %d counts (CH%u, range %u), the stream's %d to %d\n", n + 1, lo, hi, store_info[n].ch,
           store_info[n].range, want_lo, want_hi);
    return abs(hi - want_hi) <= 1 && abs(lo - want_lo) <= 1;
}

static void report(const char *what, unsigned bad, int fx) {
    printf("%s: REF_SHOW %u, drawn below %02X, %u pixels differ%s", what, fpga_read(R_REF_SHOW), view.ref_below, bad,
           bad ? "" : "\n");
    if (bad) printf(", the first at x %d\n", fx);
}

int main(void) {
    boot();
    unsigned bad;
    int fx, lx;

    // R1 from a stopped record (the stored one), R2 from a running one, both through the backend's screen readout
    scope_set_trigger_uv(64800);
    scope_set_timebase(9);  // 5 us/div: a period 40 columns
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    for (uint64_t end = gw_time_ns() + 50000000U; !stopped() && gw_time_ns() < end;) scope_poll();
    CHECK(stopped());
    wait_drawn();
    CHECK(refs_app_save(0, 1) == REF_OK && refs_app_shown(0));
    CHECK(spans_sine(0));
    amp = 30;  // the live trace now differs from R1
    period = 1600;
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    for (uint64_t end = gw_time_ns() + 30ULL * gw_ms_ns(); gw_time_ns() < end;) scope_poll();  // records of the new sine
    CHECK(refs_app_save(1, 1) == REF_OK);
    CHECK(spans_sine(1));
    // R3: a flat line at +60 counts, row 59, saved at CH1's range
    memset(store[2], 60, REF_POINTS);
    store_info[2] = (struct ref_info){0, 1, 4, 0, 9, 0, 0, 0, 0};
    held[2] = true;
    sig++;
    refs_app_show(2, true);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    for (uint64_t end = gw_time_ns() + 50000000U; !stopped() && gw_time_ns() < end;) scope_poll();
    wait_drawn();

    // The live trace alone, then with R1-R3: the first two in the slots, R3 in the frame
    refs_app_show(0, false), refs_app_show(1, false), refs_app_show(2, false);
    draw(-1);
    CHECK(fpga_read(R_REF_SHOW) == 0 && view.ref_below == 0);
    static uint16_t alone[320 * 240];
    memcpy(alone, gw_panel_frame(), sizeof alone);
    refs_app_show(0, true), refs_app_show(1, true), refs_app_show(2, true);
    uint32_t w0 = ref_data_writes;
    draw(-1);
    bad = compare(7, &fx, &lx, false);
    report("R1-R3", bad, fx);
    printf("  %u REF_DATA writes\n", ref_data_writes - w0);
    CHECK(bad == 0 && fpga_read(R_REF_SHOW) == 3 && view.ref_below == 3 && ref_data_writes - w0 == 600);
    unsigned over = 0;  // CH1's pixels of the live trace now violet: the references over the traces
    for (int y = Y_FROM; y <= Y_TO; y++)
        for (int x = X_FROM; x <= X_TO; x++) over += alone[y * 320 + x] == CH1_RGB && gw_panel_frame()[y * 320 + x] == violet;
    printf("  %u pixels of the live trace under a reference\n", over);
    CHECK(over > 20);
    w0 = ref_data_writes;
    draw(-1);  // nothing changed: nothing loaded again
    CHECK(ref_data_writes == w0);

    // Under the MCU's frame: a time cursor's dots across the references at x 160, the rest of that column violet
    draw(150);
    compare(7, &fx, &lx, true);
    const uint16_t *px = gw_panel_frame();
    unsigned pink = 0, violets = 0, other = 0;
    for (int y = Y_FROM; y <= 210; y++) {
        if (!want[y][160]) continue;
        uint16_t p = px[y * 320 + 160];
        pink += p == PINK_RGB, violets += p == violet, other += p != PINK_RGB && p != violet;
    }
    printf("a cursor across them at x 160: %u pink, %u violet, %u other\n", pink, violets, other);
    CHECK(pink > 0 && violets > 0 && other == 0);

    // Follow at 100 mV/div: R1 and R2 twice as tall, loaded again
    refs_app_set_follow(0, true), refs_app_set_follow(1, true);
    CHECK(scope_set_range_ch(1, 3));
    w0 = ref_data_writes;
    draw(-1);
    bad = compare(7, &fx, &lx, false);
    report("Follow at 100 mV/div", bad, fx);
    CHECK(bad == 0 && ref_data_writes - w0 == 600);
    CHECK(view.ref_gain[0] == 2.0f);

    // R1 cleared: R2 and R3 in the slots, none in the frame
    CHECK(refs_app_clear(0) == REF_OK);
    draw(-1);
    bad = compare(6, &fx, &lx, false);
    report("R1 cleared", bad, fx);
    CHECK(bad == 0 && fpga_read(R_REF_SHOW) == 3 && view.ref_below == 6);

    // A wrong word in R2's load (slot 0, x 161): seen there, and only there
    refs_app_layer_forget();
    fault_at = ref_data_writes + 151;
    draw(-1);
    bad = compare(6, &fx, &lx, false);
    printf("a wrong word in slot 0's column 150: %u pixels differ, x %d to %d\n", bad, fx, lx);
    CHECK(bad > 0 && fx == 161 && lx == 161);
    fault_at = 0;
    refs_app_layer_forget();
    draw(-1);
    bad = compare(6, &fx, &lx, false);
    CHECK(bad == 0);

    // All hidden: no violet, REF_SHOW 0
    refs_app_show(1, false), refs_app_show(2, false);
    draw(-1);
    bad = compare(0, &fx, &lx, false);
    report("all hidden", bad, fx);
    CHECK(bad == 0 && fpga_read(R_REF_SHOW) == 0);

    // A Single armed turns the trace layer off (LAYERS 1): R1-R3 all on the MCU's frame, the slots hidden
    memset(store[0], -40, REF_POINTS);  // R1 again: a flat line at -40 counts
    store_info[0] = (struct ref_info){0, 1, 4, 0, 9, 0, 0, 0, 0};
    held[0] = true;
    sig++;
    refs_app_show(0, true), refs_app_show(1, true), refs_app_show(2, true);
    draw(-1);
    CHECK(compare(7, &fx, &lx, false) == 0 && fpga_read(R_REF_SHOW) == 3 && view.ref_below == 3);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);  // armed, and not polled: it stays armed here
    w0 = ref_data_writes;
    draw(-1);
    bad = compare(7, &fx, &lx, false);
    report("R1-R3, the trace layer off", bad, fx);
    CHECK(bad == 0 && fpga_read(0x03) == 1 && fpga_read(R_REF_SHOW) == 0 && view.ref_below == 0);
    CHECK(ref_data_writes == w0);  // the slots kept as they are
    // R2 cleared meanwhile; the layer back (the Single done) before the next fill: no stale R2 from its slot
    CHECK(refs_app_clear(1) == REF_OK);
    draw(-1);
    for (uint64_t end = gw_time_ns() + 50000000U; !stopped() && gw_time_ns() < end;) scope_poll();
    uint32_t f1 = gw_panel_frames();
    while (gw_panel_frames() < f1 + 2) gw_run_us(50);
    bad = compare(5, &fx, &lx, false);
    report("the layer back, before a fill", bad, fx);
    CHECK(stopped() && fpga_read(0x03) == 3 && bad == 0);
    draw(-1);  // the slots take over again
    bad = compare(5, &fx, &lx, false);
    report("the layer back, filled", bad, fx);
    CHECK(bad == 0 && fpga_read(R_REF_SHOW) == 3 && view.ref_below == 5);

    // A load whose points can't be read (an erase runs): no slot shows it, the MCU can't draw it either; read again
    // once the erase is over
    refs_app_layer_forget();
    read_fails = true;
    draw(-1);
    bad = compare(0, &fx, &lx, false);
    CHECK(bad == 0 && fpga_read(R_REF_SHOW) == 0 && view.ref_below == 0);
    read_fails = false;
    w0 = ref_data_writes;
    draw(-1);
    bad = compare(5, &fx, &lx, false);
    report("read again after the erase", bad, fx);
    CHECK(bad == 0 && fpga_read(R_REF_SHOW) == 3 && view.ref_below == 5 && ref_data_writes - w0 == 600);

    CHECK(gw_bus_errors() == 0);
    printf("%llu clocks (%.2f ms model time)\n", (unsigned long long)gw_clocks(), (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
