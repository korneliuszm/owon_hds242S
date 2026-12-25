#include "xy_app.h"

#include <string.h>

#include "autoset.h"
#include "board.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "fft.h"
#include "fft_app.h"
#include "gen.h"
#include "keys.h"
#include "log.h"
#include "modes.h"
#include "res.h"
#include "scope.h"
#include "scope_keys.h"
#include "selfcal.h"
#include "timebase.h"
#include "trigout.h"
#include "usb.h"

#define PLOT_MS 150U
#define FROM_BOOT_MS 4000U      // as the FFT view
#define RECORD_MAX_MS 350U
#define SAMPLES (DEEP_LEN / 2U)  // a channel: both fit the record buffer
#define TEST_RANGE 6             // 1 V/div: the generator's +-2.5 V on +-2.5 divisions
#define TEST_AMP_MV 5000L        // open circuit, the most it gives
#define TEST_V_DIV 0.5f          // the picture's
#define INPUT_OHM 1e6f           // a channel's input

static const float FREQ_HZ[XY_FREQS] = {50, 500, 5000};
static const float RES_OHM[XY_RESISTORS] = {100, 1000, 2000, 10000, 100000};

struct work {
    uint8_t bits[XY_BYTES];
    struct xy_fold fold;
};
_Static_assert(sizeof(struct work) <= FFT_WORK_LEN * sizeof(float), "the FFT's work area holds the X-Y view's");

static struct {
    uint8_t mode, freq, res, state;
    bool dirty, have;
    uint32_t rev, last, gap, stops;
    float i_div;
    struct xy_result part;
} x = {.freq = 1, .res = 1};

static struct work *work;

// What the tester borrowed
static struct {
    struct {
        bool on, bwl, fine;
        uint8_t input;
        uint16_t probe;
        int16_t pos;
        uint32_t uv;
        int32_t level, level2;
    } ch[2];
    uint16_t tb;
    enum scope_sweep sweep;
    enum scope_acq acq;
    bool running, segs;
    enum gen_shape shape;
    double hz;
    long amp, off;
    unsigned load;
    bool out;
} was;

// The fastest timebase with at most 1000 samples a period of hz (both channels on): 4 to 8 periods in SAMPLES
static unsigned test_timebase(float hz) {
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        if ((float)timebase_rate(i, false) <= 1000.0f * hz) return i;
    }
    return TIMEBASE_BOOT;
}

static void test_setup(void) {
    float hz = FREQ_HZ[x.freq];
    scope_set_timebase(test_timebase(hz));
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // runs: a stopped record is of the old frequency
    gen_set_freq((double)hz);
}

static void borrow(void) {
    struct scope_info si;
    struct scope_trigger t;
    scope_info(&si);
    scope_trigger(&t);
    was.tb = si.timebase;
    was.running = si.running && !si.stopping;
    was.sweep = t.sweep;
    was.segs = scope_segments_on();
    was.acq = scope_acq();
    for (int i = 0; i < 2; i++) {
        struct scope_channel c;
        scope_channel(i + 1, &c);
        was.ch[i].on = c.on;
        was.ch[i].bwl = c.bwl;
        was.ch[i].fine = scope_vdiv_vernier(i + 1);
        was.ch[i].input = c.input;
        was.ch[i].probe = c.probe;
        was.ch[i].pos = c.pos;
        was.ch[i].uv = c.uv;
        was.ch[i].level = scope_level_dc_uv(i + 1);
        was.ch[i].level2 = scope_level2_dc_uv(i + 1);
    }
    was.shape = gen_shape_now();
    was.hz = gen_freq();
    was.amp = gen_amplitude_mv();
    was.off = gen_offset_mv();
    was.load = gen_load_ohm();
    was.out = gen_is_on();

    scope_set_segments(false);
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // also runs
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_display(2, true);
    for (int ch = 1; ch <= 2; ch++) {
        scope_set_probe(ch, 1);  // direct leads
        scope_set_input(ch, SCOPE_IN_DC);
        scope_set_bwl(ch, true);
        scope_set_vdiv_vernier(ch, false);
        scope_set_range_ch(ch, TEST_RANGE);
        scope_set_pos(ch, 0);
    }
    gen_set_load(0);
    gen_set_offset(0);
    gen_set_amplitude(TEST_AMP_MV);
    gen_load(GEN_SINE, false);
    test_setup();
    gen_output(true);
    log_printf("component tester: on");
}

static void give_back(void) {
    if (!was.out) gen_output(false);
    gen_set_load(was.load);
    gen_load(was.shape, false);
    gen_set_freq(was.hz);
    gen_set_amplitude(was.amp);
    gen_set_offset(was.off);
    gen_output(was.out);

    scope_set_timebase(was.tb);
    for (int i = 0; i < 2; i++) {
        int ch = i + 1;
        scope_set_probe(ch, was.ch[i].probe);
        scope_set_input(ch, (enum scope_input)was.ch[i].input);
        scope_set_bwl(ch, was.ch[i].bwl);
        scope_set_vdiv_vernier(ch, was.ch[i].fine);
        scope_set_vdiv_uv(ch, was.ch[i].uv);
        scope_set_pos(ch, was.ch[i].pos);
        scope_level_dc_restore(ch, was.ch[i].level);
        scope_level2_dc_restore(ch, was.ch[i].level2);
    }
    scope_set_display(2, was.ch[1].on);
    scope_set_acq(was.acq);
    if (was.segs) scope_set_segments(true);
    scope_set_sweep(was.sweep);
    if (!was.running) scope_stop_now();
    log_printf("component tester: off");
}

static void redo(void) {
    x.dirty = true;
    x.have = false;
    x.state = XY_READING;
    x.rev++;
}

int xy_app_get(enum xy_field f) {
    switch (f) {
    case XY_F_MODE: return x.mode;
    case XY_F_FREQ: return x.freq;
    case XY_F_RES: return x.res;
    default: return 0;
    }
}

bool xy_app_set(enum xy_field f, int v) {
    switch (f) {
    case XY_F_MODE: {
        if (v < 0 || v >= XY_MODES || v == x.mode) return true;
        if (v == XY_TESTER && (!gen_present() || !gen_can_play() || gen_lent() || gen_ramping() || trigout() != TRIGOUT_OFF)) {
            return false;
        }
        if (v != XY_OFF && (modes_current() != MODE_SCOPE || autoset_active() || selfcal_active())) return false;
        if (x.mode == XY_TESTER) give_back();
        x.mode = XY_OFF;
        if (v != XY_OFF) {
            fft_app_set(FFT_F_SHOW, 0);  // one view at a time: they share the work area
            work = (struct work *)fft_app_lend();
        }
        if (v == XY_PLOT) scope_set_display(2, true);
        x.mode = (uint8_t)v;
        if (v == XY_TESTER) borrow();
        break;
    }
    case XY_F_FREQ:
        if (v < 0 || v >= XY_FREQS) return true;
        x.freq = (uint8_t)v;
        if (x.mode == XY_TESTER) test_setup();
        break;
    case XY_F_RES:
        if (v < 0 || v >= XY_RESISTORS) return true;
        x.res = (uint8_t)v;
        break;
    default: return true;
    }
    redo();
    return true;
}

void xy_app_cancel(void) {
    if (x.mode != XY_OFF) xy_app_set(XY_F_MODE, XY_OFF);
}

bool xy_app_borrowing(void) { return x.mode == XY_TESTER; }

bool xy_app_key(int key) {
    if (x.mode != XY_TESTER) return false;
    switch (key) {
    case KEY_LEFT: xy_app_set(XY_F_FREQ, x.freq - 1); return true;
    case KEY_RIGHT: xy_app_set(XY_F_FREQ, x.freq + 1); return true;
    case KEY_DOWN: xy_app_set(XY_F_RES, x.res - 1); return true;
    case KEY_UP: xy_app_set(XY_F_RES, x.res + 1); return true;
    default: return false;
    }
}

// ---- capture ----

static bool may_read(void) {  // as fft_app.c
    return board_millis() >= FROM_BOOT_MS && !usb_tx_busy() && decode_scpi_ready() && res_decode_may_run() && !scope_relay_pulsing();
}

// 1, 2 or 5 times a power of ten, at least v
static float nice_step(float v) {
    float m = 1e-9f;
    for (;;) {
        if (v <= m) return m;
        if (v <= 2 * m) return 2 * m;
        if (v <= 5 * m) return 5 * m;
        m *= 10;
        if (m > 1e3f) return m;
    }
}

static int px(float v, int lim) {  // v in pixels from the centre, clipped
    return v > (float)lim ? lim : v < -(float)lim ? -lim : (int)(v + (v < 0 ? -0.5f : 0.5f));
}

static void draw_part(float kv1, float kv2, float hz) {
    float r = RES_OHM[x.res];
    xy_analyze(&work->fold, kv1, kv2, r, INPUT_OHM, hz, &x.part);
    // 4 divisions up: the largest current, but no finer than a twentieth of a short's, so noise isn't magnified
    float least = 2.5f / r / 20.0f, most = x.part.i_max / 4.0f;
    x.i_div = nice_step(most > least / 4.0f ? most : least / 4.0f);
    memset(work->bits, 0, XY_BYTES);
    const int cx = (int)XY_W / 2, cy = (int)XY_H / 2;
    int x0 = 0, y0 = 0, fx = 0, fy = 0;
    bool any = false;
    for (unsigned b = 0; b < XY_PHASES; b++) {
        float v, i;
        if (!xy_point(&work->fold, b, kv1, kv2, r, INPUT_OHM, &v, &i)) continue;
        int xx = cx + px(v * 25.0f / TEST_V_DIV, cx - 1), yy = cy - px(i * 25.0f / x.i_div, cy - 1);
        if (any) xy_line(work->bits, x0, y0, xx, yy);
        else fx = xx, fy = yy, any = true;
        x0 = xx, y0 = yy;
    }
    if (any) xy_line(work->bits, x0, y0, fx, fy);  // the period closes
}

static void capture(void) {
    struct scope_window w;
    scope_window(&w);
    struct scope_channel c[2];
    scope_channel(1, &c[0]);
    scope_channel(2, &c[1]);
    x.have = false;
    if (!c[0].on || !c[1].on) {
        x.state = XY_CH_OFF;
        return;
    }
    if (w.rate_hz <= 0 || w.roll || (double)(w.len < DEEP_LEN ? w.len : DEEP_LEN) * 1000.0 / w.rate_hz > (double)RECORD_MAX_MS) {
        x.state = XY_SLOW;
        return;
    }
    unsigned n = w.len < SAMPLES ? w.len : SAMPLES;
    int8_t *buf = deep_buffer(), *buf2 = buf + SAMPLES;
    bool held = deep_hold();  // both from one record
    bool ok = n >= 2U && deep_read(1, buf, n) == (int)n && deep_read(2, buf2, n) == (int)n;
    deep_resume(held);
    if (!ok) {
        x.state = XY_FAILED;
        return;
    }
    if (x.mode == XY_PLOT) {
        xy_draw(work->bits, buf, buf2, n);
    } else {
        float kv[2];
        for (int k = 0; k < 2; k++) {  // volts a count, the record's V/div and position
            for (unsigned i = 0; c[k].rec_pos && i < n; i++) {
                int8_t *p = (k ? buf2 : buf) + i;
                int s = *p - c[k].rec_pos;
                *p = (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s);
            }
            c[k].range = c[k].rec_range;
            kv[k] = (float)sk_tip_uv(&c[k]) / 25e6f;
        }
        float hz = FREQ_HZ[x.freq], period = (float)w.rate_hz / hz;
        if (!(period <= (float)n)) {
            x.state = XY_SLOW;
            return;
        }
        xy_fold(&work->fold, buf, buf2, n, period);
        draw_part(kv[0], kv[1], hz);
    }
    x.state = XY_OK;
    x.have = true;
}

void xy_app_poll(uint32_t now) {
    if (x.mode == XY_OFF) return;
    struct scope_info si;
    scope_info(&si);
    bool due = x.dirty || (si.running ? now - x.last >= x.gap : si.stops != x.stops);
    if (!due || !may_read()) return;
    // after a change (and a read's restart) the record is whole only a while later
    if (si.running && board_millis() - si.setup_ms < scope_fresh_ms()) return;
    uint32_t t0 = board_millis();
    capture();
    uint32_t took = board_millis() - t0;
    x.gap = PLOT_MS > 3U * took ? PLOT_MS : 3U * took;
    x.last = now;
    x.stops = si.stops;
    x.dirty = false;
    x.rev++;
}

void xy_app_info(struct xy_info *i) {
    memset(i, 0, sizeof *i);
    i->mode = x.mode;
    i->freq = x.freq;
    i->res = x.res;
    i->state = x.state;
    i->v_div = TEST_V_DIV;
    i->i_div = x.i_div;
    if (!x.have) return;
    i->bits = work->bits;
    i->part = x.part;
}

uint32_t xy_app_rev(void) { return x.rev; }
