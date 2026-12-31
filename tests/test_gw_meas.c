// Step 5 under our gateware's Verilated core (docs/gateware-firmware.md): scope_measure from the MEAS words against the
// record read back (max, min, mean, RMS, periods, widths, rise time, duty), the frequency counters and their gate, Auto
// Setup on an open input and on a sine from other trigger kinds, a 64K record read in pieces against the stream and
// panned past 8000 values, high resolution's record formats and measurement scale. Milliseconds are the MCU's: the
// parts that wait for passes, gates and settling run on the quick model (gw_model.h), the long captures on the design as built.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autoset.h"
#include "deepread.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "oscfmt.h"
#include "scope.h"
#include "timebase.h"
#include "wav_calc.h"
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

static unsigned n_att, link_polls;
void uart_link_poll(void) { link_polls++; }

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    n_att += index == 0x60;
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

// ---- the ADC's streams: a sine or a square per channel, in counts or (volts) through the channel's V/div ----

static struct sig {
    double period, amp, phase, duty;  // clocks; counts (volts when volts); duty > 0: a square, high that fraction
    bool on, volts;
    double off;   // counts: the position, which the DAC adds before the ADC
    double over;  // a square's overshoot, counts, over the first twentieth of each half
} sig[2];
static bool noisy;  // and a count of noise, -1 to 1

static int8_t sample_at(int k, double t) {
    if (!sig[k].on) return (int8_t)(((uint64_t)t % 3U) - 1U);  // an open input: a count of noise
    double ph = fmod(t / sig[k].period + sig[k].phase, 1.0), v;
    v = sig[k].duty > 0 ? (ph < sig[k].duty ? sig[k].amp : -sig[k].amp) : sig[k].amp * sin(2 * M_PI * ph);
    if (sig[k].over > 0 && (ph < 0.05 || (ph >= sig[k].duty && ph < sig[k].duty + 0.05))) v += ph < 0.05 ? sig[k].over : -sig[k].over;
    if (sig[k].volts) v *= 25.0 * 1000.0 / (double)scope_range_mv(scope_chan(k + 1)->range);
    if (noisy) v += (int)(((uint32_t)(int64_t)(2 * t) * 2654435761U + (uint32_t)k * 40503U) >> 16) % 3 - 1;
    v += sig[k].off;
    v = v > 127 ? 127 : v < -128 ? -128 : v;
    return (int8_t)lround(v);
}
static int8_t sample(int k, double t) {
    static struct gw_memo memo[2];
    if (!sig[k].on || sig[k].volts || sig[k].off != 0 || sig[k].over > 0 || noisy) return sample_at(k, t);  // on more than the signal's own period
    return gw_memo_at(&memo[k], sig[k].period, sig[k].amp, sig[k].phase, sig[k].duty, sample_at, k, t);
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double t = (double)clock;
    s->a_rise = (uint8_t)sample(0, t);
    s->b_rise = (uint8_t)(sig[1].on ? sample(1, t) : sample(0, t + 0.5));
    s->a_fall = s->a_rise;
    s->b_fall = s->b_rise;
}

// vertical_half.v: plus the offset, clipped, times the trim / 1024 rounded down, within 8 bits (vert_now's registers)
static int trim[2], off[2], clip[2];
static void vert_now(void) {
    trim[0] = (int16_t)fpga_read(0x64);
    trim[1] = (int16_t)fpga_read(0x65);
    off[0] = 0;
    off[1] = (int8_t)(fpga_read(0x66) >> 8);
    clip[0] = fpga_read(0x67) & 0xFF;
    clip[1] = fpga_read(0x67) >> 8;
}
static int scaled(int k, double t) {
    int s = sample(k, t) + off[k];
    s = s > clip[k] ? clip[k] : s < -clip[k] ? -clip[k] : s;
    int v = (s * trim[k]) >> 10;
    return v > 127 ? 127 : v < -128 ? -128 : v;
}

// ---- helpers ----

static void run_ms(uint32_t ms) {
    uint64_t end = gw_time_ns() + (uint64_t)ms * gw_ms_ns();
    while (gw_time_ns() < end) {
        scope_poll();
        gw_run_us(50);
    }
}

static void run_records(uint16_t n) {  // until as many more are in
    uint64_t end = gw_time_ns() + 200000000U;
    uint16_t from = fpga_read(0x19);
    while ((uint16_t)(fpga_read(0x19) - from) < n && gw_time_ns() < end) scope_poll();
    CHECK(gw_time_ns() < end);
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

// Two trace passes of the record shown: the second's edges are judged by the first's levels
static void two_passes(void) {
    scope_poll();
    uint32_t f0 = gw_panel_frames();
    uint64_t end = gw_time_ns() + 200000000U;
    while ((!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 3) && gw_time_ns() < end) gw_run_us(200);
    CHECK(gw_time_ns() < end);
}

static int8_t rec[2][65536];

static void read_all(int ch, uint32_t len) {
    for (uint32_t a = 0; a < len; a += DEEP_LEN) {
        unsigned n = len - a < DEEP_LEN ? len - a : DEEP_LEN;
        CHECK(deep_read_at(ch, rec[ch - 1] + a, a, n) == (int)n);
    }
}

// The record against the scaled stream, value i at clock o + i x per (o searched over a period); the values that
// differ at the best o. vals: samples a value of high resolution: their sum, or through CIC2 a triangle of twice as many
// about the first (docs/gateware-cic.md); a word, rounded half up, then a count, half away from zero as hres_count.
static unsigned match(int k, uint32_t len, double per, unsigned vals) {
    unsigned best = len + 1;
    vert_now();
    int n = (int)vals, set = vals > 1 ? fpga_read(0x18) : 0, cic = set >> 8, sh = set & 63, from = cic ? 1 - n : 0, all = cic ? n * n : n;
    for (double o = 0; o < sig[k].period && best; o += 1) {
        unsigned bad = 0;
        for (uint32_t i = 0; i < len && bad < best; i++) {
            int sum = 0;
            for (int j = from; j < n; j++) sum += (cic ? n - abs(j) : 1) * scaled(k, o + n * per + i * per + j * (per / n));
            sum = ((sum + (1 << sh >> 1)) >> sh) * (1 << sh);
            int want = (sum >= 0 ? sum + all / 2 : sum - all / 2) / all;
            bad += rec[k][i] != want;
        }
        best = bad < best ? bad : best;
    }
    return best;
}

static void single(void) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    poll_until(stopped, 200);
    CHECK(stopped());
}

static void single_forced(void) {  // no signal to trigger on
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    run_ms(5);
    scope_force_trigger();
    poll_until(stopped, 200);
    CHECK(stopped());
}

static double item(enum oscfmt_item it, const struct scope_meas *m) {
    double v;
    char f;
    return oscfmt_measure_value(it, m, &v, &f) ? v : NAN;
}

// ---- tests ----

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    sc.ch1.range = 4, sc.ch1.uv = 200000;  // 200 mV/div both: the attenuators stay as configured
    sc.ch2.range = 4, sc.ch2.uv = 200000;
    scope_init();
    scope_set_depth(8000);  // a set length: the timebases' own rates, which this test computes with
    CHECK(scope_hw == &scope_hw_fh && scope_can_autoset() && scope_can_selfcal());
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    gw_adc_source(adc, NULL);
    scope_set_source(1);
    scope_set_edge(false);
    scope_set_trigger_uv(0);
}

// What the gateware measures over the points in view: values START + 1 to START + 300 x STEP of the record
static void expect(int k, const struct scope_window *w, int *mx, int *mn, double *mean, double *rms) {
    *mx = -999, *mn = 999;
    double s = 0, q = 0;
    unsigned n = 0;
    int32_t end = (int32_t)((w->start16 + 300 * (int64_t)w->col16) >> 16);  // a column need not be a whole step
    for (int32_t i = w->start + 1; i <= end && i < (int32_t)w->len; i++) {
        int v = rec[k][i];
        *mx = v > *mx ? v : *mx;
        *mn = v < *mn ? v : *mn;
        s += v;
        q += (double)v * v;
        n++;
    }
    *mean = s / n;
    *rms = sqrt(q / n);
}

// A sine on CH1, a 30 % square on CH2, two channels at 5 us/div (a value a clock): the readings against the record
static void readings(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 0.13, .on = true};
    sig[1] = (struct sig){.period = 400, .amp = 60, .duty = 0.3, .on = true, .off = 10};
    scope_set_display(2, true);
    scope_set_timebase(9);
    scope_set_pos(2, 10);  // CH2's samples hold it
    single();
    two_passes();
    struct scope_window w;
    scope_window(&w);
    CHECK(w.len == 8000 && w.step == 25 && w.rate_hz == 125e6);
    for (int ch = 1; ch <= 2; ch++) {
        read_all(ch, w.len);
        int mx, mn, pos = ch == 2 ? 10 : 0;
        double mean, rms;
        expect(ch - 1, &w, &mx, &mn, &mean, &rms);
        struct scope_meas m;
        scope_measure(ch, &m);
        rms = sqrt(rms * rms - 2 * pos * mean + pos * pos);  // about the position
        double avg = m.avg_sum / 600.0, r = sqrt(m.rms_sum / 600.0);
        printf("CH%d: max %d (%d) min %d (%d) mean %.3f (%.3f) rms %.3f (%.3f) periods %d span %d\n", ch, m.max,
               mx, m.min, mn, avg, mean, r, rms, m.periods, m.span);
        CHECK(m.on && m.pos == pos && abs(m.max - mx) <= 1 && abs(m.min - mn) <= 1);
        CHECK(fabs(avg - mean) < 0.05 && fabs(r - rms) < 0.005 * rms && m.rate_hz == 125e6);
        double period = ch == 1 ? 277 : 400, hz = 125e6 / period;
        CHECK(m.periods >= 17 && fabs((double)m.span / m.periods - period) < 0.5);
        CHECK(fabs(m.scr_hz / hz - 1) < 0.002);
        double v_per_count = 0.2 / 25;
        CHECK(fabs(item(OSCFMT_MAX, &m) - (m.max - pos) * v_per_count) < 1e-6);
        CHECK(fabs(item(OSCFMT_RMS, &m) - rms * v_per_count) < 0.005 * rms * v_per_count);
        if (ch == 1) {  // a sine's 10-90 %: 2 asin(0.8) / 2 pi of its period
            double rt = item(OSCFMT_RTIME, &m) * 1e-12 * 125e6, want = period * asin(0.8) / M_PI;
            printf("CH1 rise time %.1f points (%.1f)\n", rt, want);
            CHECK(m.rt_n > 0 && fabs(rt - want) < 2.5);
        } else {  // a square: 30 % duty, 120 of 400 points high, edges within a point
            double pw = item(OSCFMT_PWIDTH, &m) * 1e-12 * 125e6, duty = item(OSCFMT_DUTY, &m);
            double rt = item(OSCFMT_RTIME, &m) * 1e-12 * 125e6;
            printf("CH2 width %.1f points, duty %.2f %%, rise %.1f points\n", pw, duty, rt);
            CHECK(fabs(pw - 120) < 1.01 && fabs(duty - 30) < 0.3 && rt >= 0.5 && rt <= 1.5);
        }
    }
    // CH1's maximum and minimum each poll, as stock's 62 and 63
    struct scope_info i;
    struct scope_meas m;
    scope_poll();
    scope_info(&i);
    scope_measure(1, &m);
    CHECK(i.max == m.max && i.min == m.min && i.max > 80);
    // The screen points (POINTS): the pairs of the columns' spans
    int8_t scr[SCOPE_SCREEN_POINTS];
    CHECK(scope_read_screen(2, scr, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);
    int hi = -200, lo = 200;
    for (unsigned c = 0; c < 300; c++) {
        hi = scr[2 * c] > hi ? scr[2 * c] : hi;
        lo = scr[2 * c + 1] < lo ? scr[2 * c + 1] : lo;
    }
    int mx, mn;
    double mean, rms;
    expect(1, &w, &mx, &mn, &mean, &rms);
    CHECK(hi == mx && lo == mn);
    scope_set_pos(2, 0);
    // An open input: no points' edges, 0 V about the position, no frequency
    sig[0].on = false;
    scope_set_display(2, false);
    single_forced();
    two_passes();
    scope_measure(1, &m);
    CHECK(m.max - m.min <= 2 && m.periods == 0 && !(item(OSCFMT_FREQ, &m) > 0));
    printf("open input: widths %d %d, rise %d, fall %d events\n", m.pw_n, m.nw_n, m.rt_n, m.ft_n);
    CHECK(m.pw_n == 0 && m.nw_n == 0 && m.rt_n == 0 && m.ft_n == 0);  // nor widths or edge times, as no period
}

// The counters: FREQ_GATE two screens' time within 100-500 ms; a running count exact to the clock, held when stopped
static void counters(void) {
    static const struct {
        unsigned tb;
        uint16_t gate;
    } gates[] = {{9, 100}, {16, 100}, {19, 240}, {20, 480}, {21, 500}};
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    for (unsigned k = 0; k < sizeof gates / sizeof gates[0]; k++) {
        scope_set_timebase(gates[k].tb);
        CHECK(fpga_read(0x96) == gates[k].gate);
    }
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};
    sig[1] = (struct sig){.period = 1000, .amp = 60, .duty = 0.5, .on = true};
    scope_set_display(2, true);
    scope_set_pos(2, 0);  // from the default; CH2's counter follows its own trigger level: inside the square
    scope_set_source(2);
    scope_set_trigger_uv(0);
    scope_set_source(1);
    scope_set_timebase(9);
    scope_run(true);
    run_ms(230);  // two 100 ms gates: the first may have begun before this signal
    for (int ch = 1; ch <= 2; ch++) {
        struct scope_meas m;
        scope_measure(ch, &m);
        double hz, want = 125e6 / (ch == 1 ? 277.0 : 1000.0);
        printf("CH%d counter: %lu edges in %lu clocks\n", ch, (unsigned long)m.gate_cycles,
               (unsigned long)m.gate_ticks);
        CHECK(oscfmt_gate_hz(&m, &hz) && fabs(hz / want - 1) < 1e-6 && fabs(item(OSCFMT_FREQ, &m) / want - 1) < 1e-6);
        CHECK(m.gate_ticks > 96U * (gw_ms_ns() / 8U) && m.gate_ticks < 100U * (gw_ms_ns() / 8U));  // one gate
    }
    scope_run(false);
    sig[0].period = 500;
    run_ms(5);
    struct scope_meas m;
    scope_measure(1, &m);
    CHECK(fabs(m.gate_ticks / (double)m.gate_cycles - 277) < 1e-3);  // the last running count stays
    // A slower sine at 50 us/div (DIV 10): its period from the points, at their rate
    scope_set_timebase(12);
    sig[0] = (struct sig){.period = 5000, .amp = 100, .on = true};
    single();
    two_passes();
    scope_measure(1, &m);
    double per = 5000 * m.rate_hz / 125e6;  // the period in points
    printf("50 us/div: %d periods in %d points at %.0f S/s (%.1f a period)\n", m.periods, m.span, m.rate_hz, per);
    CHECK(m.rate_hz < 125e6 / 4 && m.periods >= 10 && fabs((double)m.span / m.periods - per) < 0.5);
    scope_set_display(2, false);
}

#define ATT_MS 210U  // the lines' rest and their settling, 100 ms each, before the next capture

// Auto Setup on the model, the test's clock jumping over its settling waits (the model runs a round's records)
static bool autoset_run(char *toast, size_t n, unsigned *rounds) {
    uint32_t now = 100000;
    unsigned att = n_att;
    autoset_start(now);
    *rounds = 0;
    while (autoset_active() && *rounds < 20) {
        if (n_att != att) run_ms(ATT_MS);
        att = n_att;
        uint16_t n0 = fpga_read(0x19);
        uint32_t f0 = gw_panel_frames();
        for (unsigned t = 0; t < 125 && ((uint16_t)(fpga_read(0x19) - n0) < 3 || gw_panel_frames() < f0 + 3); t += 5)
            run_ms(5);  // on an open input past Auto's own trigger (100 ms at least), its record and a frame
        now += 4500;  // a round's longest wait: 2.5 s, a search step's 1.5 s, the relays'
        if (autoset_poll(now, toast, n)) return true;
        (*rounds)++;
    }
    return false;
}

// An open input from a falling pulse trigger: no signal, the kind and edge given back (and on a cancel). A sine from a
// 1 ms timeout: Edge, rising, kept, and the scope triggers (review of 3b7d0776: Auto's own trigger drew)
static void auto_open(void) {
    char toast[48];
    unsigned rounds;
    struct scope_trigger t;
    // An open input from 1 V/div: down to 50 and 10 mV and back, each attenuator across twice at most; from a negative
    // pulse trigger, which it measures with Edge rising and gives back without a signal (as OpenOSC's)
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE));
    scope_set_edge(true);
    sig[0].on = sig[1].on = false;
    scope_set_display(2, true);
    scope_set_range_ch(1, 6);
    CHECK(scope_set_vdiv_uv(2, 830000));  // a fine one of 1 V/div
    scope_set_timebase(16);
    run_ms(ATT_MS);
    struct gw_pins p0, p;
    gw_get_pins(&p0);
    n_att = 0;
    CHECK(autoset_run(toast, sizeof toast, &rounds));
    run_ms(ATT_MS);
    gw_get_pins(&p);
    struct scope_info i;
    scope_info(&i);
    printf("open input: \"%s\" after %u rounds, FE_ATT writes %u, lines %u -> %u\n", toast, rounds, n_att, p0.fe_att,
           p.fe_att);
    CHECK(strcmp(toast, "Auto Setup: no signal") == 0 && n_att <= 4 && p.fe_att == p0.fe_att && p0.fe_att == 3);
    CHECK(sc.ch1.range == 6 && sc.ch2.range == 6 && sc.ch1.uv == 1000000 && sc.ch2.uv == 830000 && i.timebase == 16);
    scope_trigger(&t);
    CHECK(t.kind == SCOPE_TK_PULSE && t.edge == SCOPE_EDGE_FALL);
    // Edge, rising while it runs; a cancel gives the kind and edge back. Either of Edge too, but Edge's falling stays
    static const struct {
        enum scope_trig_kind kind;
        enum scope_edge edge, during;
    } from[] = {{SCOPE_TK_PULSE, SCOPE_EDGE_FALL, SCOPE_EDGE_RISE}, {SCOPE_TK_RUNT, SCOPE_EDGE_EITHER, SCOPE_EDGE_RISE},
                {SCOPE_TK_EDGE, SCOPE_EDGE_EITHER, SCOPE_EDGE_RISE}, {SCOPE_TK_EDGE, SCOPE_EDGE_FALL, SCOPE_EDGE_FALL}};
    for (unsigned k = 0; k < sizeof from / sizeof from[0]; k++) {
        CHECK(scope_set_trig_kind(from[k].kind) && scope_set_edge(from[k].edge));
        autoset_start(100000);
        scope_trigger(&t);
        CHECK(t.kind == SCOPE_TK_EDGE && t.edge == from[k].during);
        autoset_cancel();
        scope_trigger(&t);
        CHECK(t.kind == from[k].kind && t.edge == from[k].edge);
    }
}

static bool moved;  // the attenuator at a part's end: a part after it waits first

static void auto_sine(void) {
    char toast[48];
    unsigned rounds;
    struct scope_trigger t;
    struct scope_info i;
    // A 200 kHz sine of 1.6 Vpp on CH1: 500 mV/div, 1 us/div, the trigger on it. From a 1 ms timeout, which the sine
    // never fires: it ends on Edge, rising, triggered (review of 3b7d0776: the kind stayed, Auto's own trigger drew it)
    CHECK(scope_set_trig_kind(SCOPE_TK_TIMEOUT) && scope_set_trig_time(false, 1000000));
    sig[0] = (struct sig){.period = 625, .amp = 0.8, .on = true, .volts = true};
    scope_set_display(2, false);
    CHECK(scope_set_vdiv_uv(1, 470000));  // its range is the one found: a step all the same
    CHECK(autoset_run(toast, sizeof toast, &rounds));
    run_ms(ATT_MS);
    scope_info(&i);
    scope_trigger(&t);
    printf("sine: \"%s\" after %u rounds, CH1 range %d, timebase %u, kind %d, state %d\n", toast, rounds,
           sc.ch1.range, i.timebase, (int)t.kind, (int)i.state);
    CHECK(strncmp(toast, "Auto CH1", 8) == 0 && strstr(toast, "500mV") && strstr(toast, "200kHz") && sc.ch1.range == 5 && sc.ch1.uv == 500000 && i.timebase == 7);
    CHECK(t.source == 1 && t.kind == SCOPE_TK_EDGE && t.edge == SCOPE_EDGE_RISE && i.state == SCOPE_TRIG);
    CHECK(scope_set_trig_time(false, SCOPE_TRIG_LOW_NS));
    sig[0].volts = false;
    scope_set_range_ch(1, 4);
    moved = true;
}

// A Single's 64K: one channel at 50 us/div (a value every 2 clocks), read in pieces against the stream; panned past
// 8000 values
static void deep(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 0.3, .on = true};
    scope_set_display(2, false);
    scope_set_timebase(12);
    CHECK(scope_can_depth() && scope_depth_max() == 65536);
    CHECK(scope_set_depth(65536) && scope_depth() == 65536 && !scope_set_depth(5000));
    single();
    struct scope_window w;
    scope_window(&w);
    CHECK(w.len == 65536 && w.pre + w.post == 65536 && w.rate_hz == 62.5e6);
    read_all(1, w.len);
    unsigned bad = match(0, w.len, 2, 1);
    printf("64K record: %u of %lu values differ from the stream, trigger at %.1f\n", bad, (unsigned long)w.len, w.trig);
    CHECK(bad == 0 && fabs(w.trig - 32768) < 4);
    CHECK(scope_set_hoff(200) && scope_hoff() == 200);  // 125 values a column: 25,000 from the centre
    int8_t a[64];
    CHECK(deep_read_at(1, a, 40000, 64) == 64 && memcmp(a, rec[0] + 40000, 64) == 0);
    struct deep_cut c;  // a save's: every 5th of 40,000 values that cover the 37,500 shown, as far as the record goes
    static int8_t cut[DEEP_BUF_LEN];
    deep_cut_shown(&c, DEEP_LEN);
    CHECK(!c.peak);
    CHECK(c.stride == 5 && c.n == 8000 && c.first == 25536 && deep_read_cut(1, cut, &c) == 8000);
    bad = 0;
    for (unsigned k = 0; k < c.n; k++) bad += cut[k] != rec[0][c.first + k * c.stride];
    c.peak = true;  // pairs: the largest first of each, the smallest second of each, of 5 pairs
    CHECK(deep_read_cut(1, cut, &c) == 8000);
    for (unsigned k = 0; k < c.n; k += 2) {
        int hi = -128, lo = 127;
        for (unsigned j = 0; j < 10; j += 2) {
            int8_t x = rec[0][c.first + k * 5 + j], y = rec[0][c.first + k * 5 + j + 1];
            hi = x > hi ? x : hi;
            lo = y < lo ? y : lo;
        }
        bad += cut[k] != hi || cut[k + 1] != lo;
    }
    printf("a save of the panned 64K record: every 5th from %lu, %u differ\n", (unsigned long)c.first, bad);
    CHECK(bad == 0);
    struct wav_meas whole, pieces;  // a long record measured in pieces is the record measured at once
    memset(&whole, 0, sizeof whole), memset(&pieces, 0, sizeof pieces);  // compared whole, padding too
    wav_measure(rec[0], 100, w.len, 62.5e6f, 0.2f, 0, &whole);
    unsigned polls = link_polls;
    CHECK(deep_measure(1, 100, w.len, 62.5e6f, 0.2f, 0, &pieces) && memcmp(&whole, &pieces, sizeof whole) == 0);
    CHECK(fabs(whole.v[0] / (125e6 / 277) - 1) < 1e-4 && link_polls - polls == 18);  // the bridge's link, a piece each
    scope_set_hoff(0);
    // two channels hold 32768 a channel
    scope_set_display(2, true);
    single();
    scope_window(&w);
    CHECK(w.len == 32768 && scope_hw->depth() == 32768 && scope_depth() == 65536);
    scope_set_display(2, false);
    CHECK(scope_set_depth(8000));
}

// Polled until a record is complete and the next capture has begun filling, then us more
static void into_next_capture(uint32_t us) {
    uint64_t end = gw_time_ns() + 200000000U;
    bool done = false;
    uint16_t n = fpga_read(0x19);
    while (gw_time_ns() < end) {
        scope_poll();
        uint16_t s = fpga_read(0x1A);
        done = done || (s & 8U) || fpga_read(0x19) != n;
        if (done && ((s & 7U) == 2U || (s & 7U) == 3U)) break;
        gw_run_us(20);
    }
    CHECK(gw_time_ns() < end);
    gw_run_us(us);
}

static bool stopping(void) {  // after a poll: the state shown
    struct scope_info i;
    scope_poll();
    scope_info(&i);
    return i.running && i.stopping && i.state == SCOPE_READY;
}

// The capture just set up, us into its filling
static void filling(uint32_t us) {
    uint64_t end = gw_time_ns() + 200000000U;
    uint16_t st = 0;
    while (st != 2U && st != 3U && gw_time_ns() < end) {
        scope_poll();
        st = fpga_read(0x1A) & 7U;
        gw_run_us(20);
    }
    CHECK(gw_time_ns() < end);
    gw_run_us(us);
}

// Running, the whole memory is half the ring at 1 ms/div (DIV 62, 16 ms a record): 3 ms into the next capture the last
// record is there and a Stop keeps it at once. A Single's 64K (DIV 31) or two channels' 32K write over the shown record
// (acquire.v): 3 ms into one a pause is refused (a lease waits first: test_gw_scpi), and a Stop returns at once and
// waits (state READY) for the capture, whose record, equal to the stream, is then shown. The first capture after a
// Single's drops it too: in Normal with nothing to trigger on the Stop waits until a second Stop drops the capture: no record.
// Triggered late (30 ms, past the capture's own time), a Stop 0.5 ms after the trigger ends with that record (review of
// 5bedc87a).
static void mid_capture(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 0.3, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    scope_set_display(2, false);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(16);
    CHECK(scope_set_depth(65536));
    scope_run(true);
    run_ms(60);
    into_next_capture(3000);
    CHECK(scope_busy_ms() == 0 && scope_has_record());
    uint64_t t0 = gw_time_ns();
    scope_run(false);
    uint64_t took = gw_time_ns() - t0;
    scope_poll();
    struct scope_window w;
    scope_window(&w);
    read_all(1, w.len);
    unsigned bad = match(0, w.len, 62, 1);
    printf("running, stopped 3 ms into a capture: the last record at once, %u of %lu values differ\n", bad,
           (unsigned long)w.len);
    CHECK(took < 100000U && stopped() && w.len == 32768 && bad == 0);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    filling(3000);
    uint32_t busy = scope_busy_ms();
    CHECK(busy > 12 && busy < 25 && !deep_hold() && !scope_paused() && !scope_has_record());
    t0 = gw_time_ns();
    scope_run(false);
    took = gw_time_ns() - t0;
    CHECK(took < 100000U && stopping() && !scope_pause(true));  // the call: a few bus accesses, no wait
    poll_until(stopped, 30);
    scope_window(&w);
    read_all(1, w.len);
    bad = match(0, w.len, 31, 1);
    printf("64K, stopped 3 ms into a Single (%.1f us in the call): %u of %lu values differ\n", (double)took / 1e3,
           bad, (unsigned long)w.len);
    CHECK(stopped() && w.len == 65536 && bad == 0);
    // two channels: 32768 words, also past half the ring
    scope_set_display(2, true);
    scope_run(true);
    filling(3000);
    scope_run(false);
    CHECK(stopping());
    poll_until(stopped, 30);
    scope_window(&w);
    read_all(1, w.len);
    read_all(2, w.len);
    unsigned bad1 = match(0, w.len, 62, 1), bad2 = match(1, w.len, 62, 1);
    printf("32K two channels, stopped 3 ms into a Single: %u and %u values differ\n", bad1, bad2);
    CHECK(stopped() && w.len == 32768 && bad1 == 0 && bad2 == 0);
    // Normal, the signal gone mid-capture: the Stop waits for a trigger (still at 30 ms), a second drops the capture
    scope_set_display(2, false);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    filling(3000);
    sig[0].on = false;
    scope_run(false);
    run_ms(30);
    CHECK(stopping() && scope_busy_ms() == UINT32_MAX);
    t0 = gw_time_ns();
    scope_run(false);
    took = gw_time_ns() - t0;
    scope_poll();
    int8_t a[64];
    printf("Normal, no trigger: a second Stop after 30 ms, %.1f us in the call\n", (double)took / 1e3);
    CHECK(took < 100000U && stopped() && !scope_has_record() && deep_read_at(1, a, 0, 64) == -1);
    // armed past its time, then triggered at 30 ms: a Stop 0.5 ms later waits the post-trigger time for the record
    scope_run(true);
    run_ms(30);
    CHECK(scope_busy_ms() == UINT32_MAX && !scope_has_record());
    sig[0].on = true;
    gw_run_us(500);
    uint32_t post = scope_busy_ms();
    scope_run(false);
    CHECK(stopping());
    poll_until(stopped, 30);
    scope_window(&w);
    read_all(1, w.len);
    int after = 0, before = 0;
    for (uint32_t k = 0; k < 4000; k++) {
        after = abs(rec[0][16384 + 200 + k]) > after ? abs(rec[0][16384 + 200 + k]) : after;
        before = abs(rec[0][16384 - 200 - k]) > before ? abs(rec[0][16384 - 200 - k]) : before;
    }
    printf("Normal, triggered 30 ms in, a Stop 0.5 ms later (%lu ms left): %s, trigger at %.1f, peaks %d before, %d "
           "after\n", (unsigned long)post, stopped() && scope_has_record() ? "its record" : "no record", w.trig, before,
           after);
    CHECK(post > 5 && post < 15 && stopped() && scope_has_record() && w.len == 32768);
    CHECK(fabs(w.trig - 16384) < 30 && before <= 3 && after > 50);
    // the Mode key's Stop and a new acquisition mode never wait for the capture under way
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    filling(3000);
    t0 = gw_time_ns();
    scope_set_acq(SCOPE_ACQ_PEAK);
    CHECK(gw_time_ns() - t0 < 200000U);
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    filling(3000);
    t0 = gw_time_ns();
    scope_stop_now();
    CHECK(gw_time_ns() - t0 < 100000U && !scope_has_record());
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    CHECK(scope_set_depth(8000));
    scope_set_timebase(9);
    scope_run(true);
}

// Polled for ms, a record read (the decoder's tick) every `every` ms; true if a record was complete at some poll
static bool reads_while(uint32_t ms, uint32_t every, unsigned *refused) {
    uint64_t end = gw_time_ns() + (uint64_t)ms * gw_ms_ns(), next = 0;
    bool seen = false;
    int8_t a[64];
    while (gw_time_ns() < end) {
        if (gw_time_ns() >= next) {
            *refused += deep_read_at(1, a, 0, sizeof a) == -1;
            next = gw_time_ns() + (uint64_t)every * gw_ms_ns();
        }
        scope_poll();
        seen = seen || scope_has_record();
        gw_run_us(50);
    }
    return seen;
}

// Review of 316c12f7: a read refused while a capture over the shown record ran restarted that capture, so with the
// decoder's reads more often than a capture lasts none completed and a waiting Stop never ended. A Single's 64K at
// 1 ms/div (16 ms), a read every 5 ms: refused, the capture completes; a Stop waiting meanwhile ends with its record.
// test_scope_hw does the same at 100 ms/div on a fake ACQ_STATUS (500 ms between reads, as the decoder's tick).
static void reads_mid_capture(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 0.3, .on = true};
    scope_set_display(2, false);
    scope_set_timebase(16);
    CHECK(scope_set_depth(65536));
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    filling(1000);
    unsigned refused = 0;
    CHECK(scope_busy_ms() > 0 && !scope_has_record());
    bool done = reads_while(40, 5, &refused);
    printf("64K at 1 ms/div, a read every 5 ms: %u refused, a record %s\n", refused, done ? "completed" : "never");
    CHECK(done && refused >= 1 && stopped());
    scope_run(true);
    filling(1000);
    scope_run(false);
    CHECK(stopping());
    refused = 0;
    reads_while(40, 5, &refused);
    struct scope_window w;
    scope_window(&w);
    CHECK(stopped() && scope_has_record() && w.len == 65536 && refused >= 1);
    // Auto Setup over a waiting Stop gives back a stopped scope, at once: no capture awaited at its end
    // (provisional, 2026-12-19: chosen for the owner, to confirm)
    scope_run(true);
    filling(1000);
    scope_run(false);
    CHECK(stopping());
    autoset_start(100000);
    autoset_cancel();
    scope_poll();
    CHECK(stopped());
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    CHECK(scope_set_depth(8000));
    scope_set_timebase(9);
    scope_run(true);
}

// The whole memory running and as a Single, each format, against the stream; the trigger's step with the interleaving;
// the counter and the measured period at the record's own rate
static void whole(bool one_shot) {
    static const struct {
        unsigned tb, acq, two;
        bool one_shot;
        uint32_t len;
        double rate, per;  // clocks a value
        unsigned sum;
    } c[] = {
        {10, SCOPE_ACQ_SAMPLE, 0, false, 32768, 125e6, 1, 1},
        {12, SCOPE_ACQ_SAMPLE, 0, false, 32768, 31.25e6, 4, 1},
        {12, SCOPE_ACQ_SAMPLE, 1, false, 16384, 125e6 / 7, 7, 1},
        {13, SCOPE_ACQ_SAMPLE, 1, true, 32768, 125e6 / 7, 7, 1},
        {10, SCOPE_ACQ_HRES, 0, false, 8000, 125e6 / 3, 3, 3},
        {12, SCOPE_ACQ_HRES, 0, true, 8000, 125e6 / 13, 13, 13},
        {12, SCOPE_ACQ_HRES, 1, false, 8000, 125e6 / 14, 14, 14},
        {13, SCOPE_ACQ_HRES, 1, true, 8000, 125e6 / 26, 26, 26},
    };
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 0.3, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    CHECK(scope_set_depth(65536));
    for (unsigned k = 0; k < sizeof c / sizeof c[0]; k++) {
        if (c[k].one_shot != one_shot) continue;
        scope_set_display(2, c[k].two);
        scope_set_acq((enum scope_acq)c[k].acq);
        scope_set_timebase(c[k].tb);
        if (c[k].one_shot) {
            single();
        } else {
            scope_set_sweep(SCOPE_SWEEP_AUTO);
            run_records(4);  // the first after a Single drops its record; then halves
            run_ms(50);      // three pictures: an edge is judged by the levels of the one before
            into_next_capture(0);
            CHECK(scope_has_record() && scope_busy_ms() == 0);
            scope_run(false);
        }
        two_passes();
        struct scope_window w;
        struct scope_meas m;
        scope_window(&w);
        scope_measure(1, &m);
        read_all(1, w.len);
        unsigned bad = match(0, w.len, c[k].per, c[k].sum), bad2 = 0;
        if (c[k].two) {
            read_all(2, w.len);
            bad2 = match(1, w.len, c[k].per, c[k].sum);
        }
        double hz = m.span ? m.rate_hz * m.periods / m.span : 0;  // the counter holds its value while stopped
        printf("whole memory, timebase %u, mode %u, %u channels, %s: %lu at %.5g, %u and %u differ, %.6g Hz\n", c[k].tb,
               c[k].acq, c[k].two + 1, c[k].one_shot ? "Single" : "running", (unsigned long)w.len, w.rate_hz, bad, bad2,
               hz);
        CHECK(w.len == c[k].len && fabs(w.rate_hz / c[k].rate - 1) < 1e-9 && bad == 0 && bad2 == 0);
        CHECK(fabs(w.trig - w.len / 2) < 4);
        CHECK(fabs(hz / (125e6 / 277) - 1) < 0.01);
        int32_t at;  // the trace's column of the trigger is the centre's
        struct scope_display d;
        scope_display(&d);
        at = d.trig_x;
        CHECK(at >= -1 && at <= 1 && d.map_len == w.len && d.map_span <= (int32_t)w.len);
    }
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_display(2, false);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
}

static void whole_running(void) { whole(false); }

static void whole_single(void) {
    whole(true);
    scope_set_timebase(9);  // 5 us/div: interleaved now, where the timebase's own rate is 125 MS/s
    CHECK((fpga_read(0x11) & 3U) == 2U && scope_trig_step_ns() == 4 && scope_timebase_rate_hz(9) == 250e6);
    scope_set_timebase(10);
    CHECK((fpga_read(0x11) & 3U) == 1U && scope_trig_step_ns() == 8);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    CHECK((fpga_read(0x11) & 3U) == 2U && scope_trig_step_ns() == 4);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    CHECK(scope_set_depth(8000));
    scope_set_timebase(9);
    CHECK((fpga_read(0x11) & 3U) == 1U && scope_timebase_rate_hz(9) == 125e6);
}

// Roll with the whole memory's half, 32K (a short divider written behind the backend to fill the ring quickly, as
// test_gw_display): each piece read is its own part of the ring, oldest to newest, together the sine without a step
static void roll_long(void) {
    sig[0] = (struct sig){.period = 4100, .amp = 100, .on = true};  // 1025 values a period: 8000 is no whole number
    scope_set_display(2, false);
    CHECK(scope_set_depth(65536));
    scope_set_timebase(22);  // 100 ms/div: rolling
    scope_poll();
    CHECK(fpga_read(0x11) & 0x40);
    fpga_write(0x12, 4);  // DIV 4: the ring's 32,768 words in 2 ms
    fpga_write(0x13, 0);
    fpga_write(0x10, 1);
    uint32_t c = 0;
    while (c < 32768 + 3000) {
        scope_poll();
        c = fpga_read(0x1E) | (uint32_t)fpga_read(0x1F) << 16;
    }
    scope_run(false);
    struct scope_window w;
    scope_window(&w);
    CHECK(w.len == 32768 && w.roll);
    read_all(1, w.len);
    unsigned jumps = 0;
    for (unsigned k = 1; k < w.len; k++) jumps += abs(rec[0][k] - rec[0][k - 1]) > 2;  // 0.61 counts a value at most
    int8_t last[DEEP_LEN];
    CHECK(deep_read(1, last, DEEP_LEN) == (int)DEEP_LEN);
    bool first_differs = memcmp(rec[0], rec[0] + 8000, 8000) != 0;
    printf("32K roll: %u steps over the record; pieces 0 and 8000 %s\n", jumps, first_differs ? "differ" : "equal");
    CHECK(jumps == 0 && first_differs && memcmp(rec[0], last, DEEP_LEN) == 0);  // deep_read: the oldest 8000
    CHECK(scope_set_depth(8000));
    scope_set_timebase(9);
    scope_run(true);
}

// High resolution: one channel's values of DIV samples through CIC2; two channels' of 2 x DIV, A's word then B's, at half the
// rate; measurements in counts as the record's
static void hires(void) {
    CHECK(scope_can_hires() && scope_set_acq(SCOPE_ACQ_HRES) && scope_acq() == SCOPE_ACQ_HRES && !scope_peak());
    sig[0] = (struct sig){.period = 277, .amp = 100, .phase = 0.3, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    scope_set_display(2, false);
    scope_set_timebase(10);  // DIV 3
    single();
    CHECK((fpga_read(0x11) & 0x20) && fpga_read(0x18) == 0x100);  // CIC2, no shift
    struct scope_window w;
    scope_window(&w);
    read_all(1, w.len);
    unsigned bad = match(0, w.len, 3, 3);
    printf("high resolution, one channel: %u of %lu values differ\n", bad, (unsigned long)w.len);
    CHECK(w.len == 8000 && fabs(w.rate_hz / (125e6 / 3) - 1) < 1e-9 && bad == 0);
    two_passes();
    struct scope_meas m;
    scope_measure(1, &m);
    int mx, mn;
    double mean, rms;
    expect(0, &w, &mx, &mn, &mean, &rms);
    CHECK(abs(m.max - mx) <= 1 && abs(m.min - mn) <= 1 && fabs(m.avg_sum / 600.0 - mean) < 0.05);
    CHECK(m.periods > 0);
    scope_set_display(2, true);
    single();
    scope_window(&w);
    read_all(1, w.len);
    read_all(2, w.len);
    unsigned bad1 = match(0, w.len, 4, 4), bad2 = match(1, w.len, 4, 4);
    printf("high resolution, two channels: %u and %u of %lu values differ\n", bad1, bad2, (unsigned long)w.len);
    CHECK(w.rate_hz == 31.25e6 && bad1 == 0 && bad2 == 0);
    // at 2 ms/div two channels' values of 2 x DIV samples are shifted to fit; still in counts
    scope_set_timebase(17);
    sig[0].period = 200000;
    single();
    uint32_t div = fpga_read(0x12) | (uint32_t)fpga_read(0x13) << 16, shift = 0;
    while (4ULL * div * div > 256ULL << shift) shift++;
    two_passes();
    scope_window(&w);
    read_all(1, w.len);
    expect(0, &w, &mx, &mn, &mean, &rms);
    scope_measure(1, &m);
    printf("2 ms/div: DIV %lu, shift %u; max %d (%d)\n", (unsigned long)div, fpga_read(0x18) & 63, m.max, mx);
    CHECK(shift > 8 && fpga_read(0x18) == (0x100 | shift) && abs(m.max - mx) <= 1 && mx > 90);
    scope_set_acq(SCOPE_ACQ_PEAK);  // peak and high resolution are one setting: never both
    single();
    CHECK(scope_peak() && scope_acq() == SCOPE_ACQ_PEAK && (fpga_read(0x11) & 0x24) == 0x04);
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_display(2, false);
}

// The readings of small signals under a count of noise, CH1 a sine and CH2 a 30 % square, whatever a value sums; per:
// their period in clocks
static void small_readings(const char *what, double per, bool two) {
    struct scope_window w;
    scope_window(&w);
    double clocks = 125e6 / w.rate_hz;
    for (int ch = 1; ch <= (two ? 2 : 1); ch++) {
        struct scope_meas m;
        scope_measure(ch, &m);
        double period = m.periods ? (double)m.span / m.periods * clocks : 0, duty = item(OSCFMT_DUTY, &m);
        double pw = item(OSCFMT_PWIDTH, &m) * 0.125e-3, nw = item(OSCFMT_NWIDTH, &m) * 0.125e-3;  // ps: clocks
        double rt = item(OSCFMT_RTIME, &m) * 0.125e-3, ft = item(OSCFMT_FTIME, &m) * 0.125e-3;
        double high = ch == 1 ? 0.5 : 0.3, edge = ch == 1 ? asin(0.8) / M_PI : 0;
        printf("%s, CH%d: swing %d, %d periods of %.1f clocks (%.0f), widths %.1f and %.1f, duty %.1f %%, rise %.1f, "
               "fall %.1f\n", what, ch, m.max - m.min, m.periods, period, per, pw, nw, duty, rt, ft);
        CHECK(m.periods >= 10 && m.periods <= 15 && fabs(period / per - 1) < 0.01);  // one false edge: 7 % off
        CHECK(fabs(pw / per - high) < 0.04 && fabs(nw / per - (1 - high)) < 0.04 && fabs(duty - 100 * high) < 4);
        CHECK(fabs(rt / per - edge) < 0.09 && fabs(ft / per - edge) < 0.09);
    }
}

// The trigger level within a signal of a few counts
static void small_setup(void) {
    noisy = true;
    scope_set_pos(1, 0);
    scope_set_pos(2, 0);
    scope_set_source(1);
    scope_set_trigger_uv(0);
}

// High resolution at 10 to 50 us/div sums few samples a value (DIV 3 to 13): edges are judged by a count of that sum
static void hires_small(void) {
    small_setup();
    CHECK(scope_set_acq(SCOPE_ACQ_HRES));
    static const struct {
        unsigned tb;
        double per;
        const char *one, *two;
    } c[] = {{10, 1000, "10 us/div", "10 us/div, two channels"}, {11, 2000, "20 us/div", "20 us/div, two channels"},
             {12, 5000, "50 us/div", "50 us/div, two channels"}};
    for (unsigned k = 0; k < 6; k++) {
        bool two = k & 1;
        sig[0] = (struct sig){.period = c[k / 2].per, .amp = 5, .phase = 0.3, .on = true};
        sig[1] = (struct sig){.period = c[k / 2].per, .amp = 5, .duty = 0.3, .on = true};
        scope_set_display(2, two);
        scope_set_timebase(c[k / 2].tb);
        single_forced();  // the trigger's hysteresis is 12 counts
        CHECK(fpga_read(0x11) & 0x20);
        two_passes();
        small_readings(two ? c[k / 2].two : c[k / 2].one, c[k / 2].per, two);
        if (k > 1) continue;
        sig[0].amp = sig[1].amp = 0;  // noise alone: below the least swing, so nothing is read from it
        single_forced();
        two_passes();
        for (int ch = 1; ch <= (two ? 2 : 1); ch++) {
            struct scope_meas m;
            scope_measure(ch, &m);
            CHECK(m.max - m.min <= 2 && m.periods == 0 && m.pw_n == 0 && m.nw_n == 0 && m.rt_n == 0 && m.ft_n == 0);
        }
    }
    noisy = false;
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_display(2, false);
}

// The same while captures repeat and the format changes under them: each set's levels are its own format's
static void hires_live(void) {
    small_setup();
    sig[0] = (struct sig){.period = 1000, .amp = 14, .phase = 0.3, .on = true};
    sig[1] = (struct sig){.period = 1000, .amp = 14, .duty = 0.3, .on = true};
    scope_set_timebase(10);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    for (unsigned k = 0; k < 5; k++) {
        bool two = k & 2;
        scope_set_display(2, two);
        scope_set_acq(k & 1 ? SCOPE_ACQ_SAMPLE : SCOPE_ACQ_HRES);
        run_ms(50);
        CHECK(((fpga_read(0x11) & 0x20) != 0) == !(k & 1) && (fpga_read(0x11) & 0x80));
        small_readings(k & 1 ? "running, sample" : "running, high resolution", 1000, two);
    }
    noisy = false;
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_display(2, false);
}

// Amplitude: a level where the trace has one, whatever rings over it, else the extreme; the swing follows no change of it.
// Sample and peak from the 600 points, high resolution from the record, its sums counting anything; roll; zoomed after a stop
static void amplitudes(void) {
    static const struct {
        const char *name;
        struct sig s;
        int amp;  // 0: the swing
    } c[] = {{"square, 20 counts over", {.period = 1000, .amp = 60, .duty = 0.5, .over = 20, .on = true}, 120},
             {"pulse of 1 %", {.period = 15000, .amp = 60, .duty = 0.01, .on = true}, 120},
             {"pulse of 99 %", {.period = 15000, .amp = 60, .duty = 0.99, .on = true}, 120},
             {"square off centre, clipped", {.period = 1000, .amp = 70, .duty = 0.5, .off = 80, .on = true}, 0},
             {"sine", {.period = 1000, .amp = 80, .on = true}, 0},
             {"open input", {.on = false}, 0}};
    scope_set_display(2, true);
    scope_set_source(1);
    for (int mode = 0; mode < 3; mode++) {
        CHECK(scope_set_acq(mode == 2 ? SCOPE_ACQ_HRES : mode ? SCOPE_ACQ_PEAK : SCOPE_ACQ_SAMPLE));
        for (unsigned k = 0; k < sizeof c / sizeof c[0]; k++) {
            sig[0] = sig[1] = c[k].s;
            scope_set_timebase(mode ? 10 : 9);
            single_forced();
            two_passes();
            vert_now();
            for (int ch = 1; ch <= 2; ch++) {
                struct scope_meas m;
                scope_measure(ch, &m);
                int swing = m.max - m.min, want = c[k].amp ? c[k].amp * trim[ch - 1] / 1024 : swing;
                printf("%s, %s, CH%d: amplitude %d of a swing of %d (%d)\n", mode == 2 ? "high resolution" : mode ? "peak" : "sample",
                       c[k].name, ch, m.vamp, swing, want);
                CHECK(abs(m.vamp - want) <= 2 && (!c[k].s.over || swing > want + 30));
                CHECK(fabs(item(OSCFMT_VAMP, &m) - m.vamp * 0.2 / 25) < 1e-9);
                if (!c[k].s.off) CHECK(fabs(item(OSCFMT_PKPK, &m) - swing * 0.2 / 25) < 1e-6);  // clipped: to the rail
            }
        }
    }
    // Zoomed in on one level there is no swing left to have two; out again as before
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    sig[0] = c[0].s;
    scope_set_timebase(9);
    single_forced();
    two_passes();
    struct scope_meas m;
    static const unsigned tb[] = {9, 10, 7, 9};
    for (unsigned k = 0; k < 4; k++) {
        CHECK(scope_set_timebase(tb[k]));
        two_passes();
        scope_measure(1, &m);
        printf("stopped at timebase %u: amplitude %d of %d\n", tb[k], m.vamp, m.max - m.min);
        CHECK(abs(m.vamp - 120 * trim[0] / 1024) <= 2);
    }
    sig[0] = sig[1] = (struct sig){.on = false};
    scope_set_display(2, false);
}

struct part {
    const char *name;
    void (*run)(void);
};

// A fine timebase with a set record length: the rate is the written divider's, not the timebase's nominal
static void fine_rate_at(uint64_t ns, double per_clocks, bool two) {
    sig[0] = sig[1] = (struct sig){.period = per_clocks, .amp = 60, .duty = 0.3, .on = true};
    scope_set_display(2, two);
    scope_set_source(1);
    CHECK(scope_set_vernier(true));
    CHECK(scope_set_timebase(timebase_of_ns(ns)));
    single();
    two_passes();
    struct scope_window w;
    scope_window(&w);
    struct scope_meas m;
    scope_measure(1, &m);
    uint32_t div = fpga_read(0x12) | (uint32_t)fpga_read(0x13) << 16;
    double real = 125e6 * ((fpga_read(0x11) & 3U) == 2 ? 2 : 1) / div;
    CHECK(fabs(w.rate_hz / real - 1) < 1e-4);
    CHECK(fabs(item(OSCFMT_PWIDTH, &m) * 1e-6 / (0.3 * per_clocks * 8e-3) - 1) < 2e-3);
}
static void fine_rate(void) {
    fine_rate_at(490000, 122 * 400, true);   // div 122
    fine_rate_at(490000, 122 * 400, false);
    fine_rate_at(4980000, 1245 * 400, true); // div 1245
    fine_rate_at(500000, 125 * 400, true);   // the list's step: exact
    fine_rate_at(5000000, 1250 * 400, true);
    fine_rate_at(2000000, 500 * 400, true);
    fine_rate_at(1000000, 250 * 400, false);
    fine_rate_at(20000, 5 * 400, true);
    fine_rate_at(13000, 3 * 400, true);    // fine, divider 3
    fine_rate_at(30000, 7 * 400, true);    // fine, divider 7
    scope_set_vernier(false);
    scope_set_display(2, false);
}

static const struct part parts[] = {
    {"readings", readings},
    {"fine_rate", fine_rate},
    {"amplitudes", amplitudes},
    {"counters", counters},
    {"auto_open", auto_open},
    {"auto_sine", auto_sine},
    {"deep", deep},
    {"mid_capture", mid_capture},
    {"reads_mid_capture", reads_mid_capture},
    {"roll_long", roll_long},
    {"whole_running", whole_running},
    {"whole_single", whole_single},
    {"hires", hires},
    {"hires_small", hires_small},
    {"hires_live", hires_live},
};
#define PARTS (sizeof parts / sizeof parts[0])

static bool wanted(int argc, char **argv, const char *name) {  // the parts named, all of them without a name
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], name)) return true;
    return argc < 2;
}

int main(int argc, char **argv) {
    boot();
    unsigned ran = 0;
    for (unsigned i = 0; i < PARTS; i++) {
        if (!wanted(argc, argv, parts[i].name)) continue;
        if (moved) run_ms(ATT_MS);
        moved = false;
        parts[i].run();
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS : (unsigned)argc - 1U));  // a name that fits none would pass for nothing
    CHECK(gw_bus_errors() == 0);
    printf("%llu clocks (%.2f ms model time)\n", (unsigned long long)gw_clocks(), (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
