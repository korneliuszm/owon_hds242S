// zoyi_scpi.c's record commands on our gateware's Verilated core (docs/gateware-firmware.md step 5): ACQ:MDEP judged
// and answered from the next capture's format, not a stored record's; WAV:FRAM? and WAV:DATA? describing the record the
// lease takes after a timebase or length change; WAV:DATA? of a 64K record while captures follow each other; a lease
// with no record to hold (Normal, the signal gone) answers NAN and leaves the scope running, and one during a waiting
// Stop at once; WAV:POIN's STR, PEAK and MEAN points of long records, read in pieces, against the record. And the
// trigger's coupling (osc_scpi.c), edge and noise reject in the trigger's registers. WAV:FRAM?'s channels with a key
// between their pieces: one record's, or 128s with -230 (also of averages and segments, read as they run). The parts
// that wait out leases and settling run on the quick model (gw_model.h), the long captures on the design as built.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode_scpi.h"
#include "deepread.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "keyev.h"
#include "keys.h"
#include "modes.h"
#include "osc_scpi.h"
#include "res.h"
#include "oscfmt.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "scpi.h"
#include "sertrig.h"
#include "trigout.h"
#include "usb.h"
#include "wav_calc.h"
#include "zoyi_scpi.h"

enum trigout_err trigout_source_gen(void) { return TRIGOUT_NONE; }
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
static unsigned n_cmds;  // ACQ_CMD writes: captures started and stopped
void fpga_write(uint8_t index, uint16_t value) {
    n_cmds += index == 0x10;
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

// The rest of the main image as zoyi_scpi.c sees it: the scope screen, no key, the record buffer free
bool res_acq_may_hold(void) { return true; }
uint16_t keys_code(void) { return KEYS_IDLE; }
void sertrig_poll(void) {}
void uart_link_poll(void) { gw_run_us(10); }  // the lease's wait polls it: the model's time passes there
enum app_mode modes_current(void) { return MODE_SCOPE; }
bool modes_set(enum app_mode m, uint32_t now) {
    (void)now;
    return m == MODE_SCOPE;
}
void modes_scope_run(bool run) { scope_run(run); }
bool usb_tx_busy(void) { return false; }
bool decode_scpi_ready(void) { return true; }
void decode_scpi_register(void) {}
void dlog_app_register(void) {}
void mb_register(void) {}
int keyev_by_name(const char *n) {
    (void)n;
    return 0;
}

// ---- the ADC: a sine per channel, and the vertical scaling the record holds it at (as test_gw_meas) ----

static struct sig {
    double period, amp, phase;
    bool on;
} sig[2];

// A 5 MHz square (25 clocks) with 24 ns edges and a count of noise either way, as a 1X probe shows Gen Out's
static bool square;
static int8_t edges(double t) {
    uint64_t n = (uint64_t)(2 * t) * 0x9E3779B97F4A7C15U;
    double p = fmod(t, 25), v = p < 3 ? p / 3 : p < 12.5 ? 1 : p < 15.5 ? (15.5 - p) / 3 : 0;
    return (int8_t)lround(100 * v - 50 + (double)(int)((n >> 40) % 3U) - 1);
}

static int8_t sample_at(int k, double t) {
    double v = sig[k].amp * sin(2 * M_PI * fmod(t / sig[k].period + sig[k].phase, 1.0));
    return (int8_t)lround(v > 127 ? 127 : v < -128 ? -128 : v);
}

// Triangles instead of the sines (points_long): each channel's period and peak
static bool triangle;
static int8_t tri(int k, double t) {
    double p = fmod(t / sig[k].period + sig[k].phase, 1.0);
    return (int8_t)lround(sig[k].amp * (p < 0.5 ? 4 * p - 1 : 3 - 4 * p));
}

static int8_t sample(int k, double t) {
    static struct gw_memo memo[2];
    if (square) return edges(t);
    if (triangle && sig[k].on) return tri(k, t);
    if (!sig[k].on) return (int8_t)(((uint64_t)t % 3U) - 1U);
    return gw_memo_at(&memo[k], sig[k].period, sig[k].amp, sig[k].phase, 0, sample_at, k, t);
}

static int trim[2], off[2], clip[2];

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double t = (double)clock;
    s->a_rise = (uint8_t)sample(0, t);
    s->b_rise = (uint8_t)(sig[1].on ? sample(1, t) : sample(0, t + 0.5) - (square ? off[1] : 0));
    s->a_fall = s->a_rise;
    s->b_fall = s->b_rise;
}

static int scaled(int k, double t) {
    int s = sample(k, t) + off[k];
    s = s > clip[k] ? clip[k] : s < -clip[k] ? -clip[k] : s;
    int v = (s * trim[k]) >> 10;
    return v > 127 ? 127 : v < -128 ? -128 : v;
}

static int8_t rec[65536];

// The record against the scaled stream, value i at clock o + i x per (o searched over a period): values that differ
static unsigned match(int k, uint32_t len, double per) {
    trim[0] = (int16_t)fpga_read(0x64);
    trim[1] = (int16_t)fpga_read(0x65);
    off[1] = (int8_t)(fpga_read(0x66) >> 8);
    clip[0] = fpga_read(0x67) & 0xFF;
    clip[1] = fpga_read(0x67) >> 8;
    unsigned best = len + 1;
    for (double o = 0; o < sig[k].period && best; o += 1) {
        unsigned bad = 0;
        for (uint32_t i = 0; i < len && bad < best; i++) bad += rec[i] != scaled(k, o + i * per);
        best = bad < best ? bad : best;
    }
    return best;
}

static void run_ms(uint32_t ms) {
    uint64_t end = gw_time_ns() + (uint64_t)ms * gw_ms_ns();
    while (gw_time_ns() < end) {
        scope_poll();
        gw_run_us(50);
    }
}

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return !i.running;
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

// ---- the client ----

static char tb[512];
static uint8_t reply[2 * 65536 + 600];
static size_t reply_len;

// Between a reply's pieces: called before piece between_at (1: the second)
static void (*between)(void);
static int between_at;

// A line through the parser, every streamed piece taken as a transport would
static void run(const char *line) {
    static char lb[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb};
    strcpy(lb, line);
    reply_len = 0;
    if (!scpi_execute(lb, strlen(lb), &out)) return;
    memcpy(reply, tb, out.len);
    reply_len = out.len;
    const uint8_t *p = out.ext;
    size_t n = out.ext_len;
    for (int k = 1; p && n; k++) {
        CHECK(reply_len + n <= sizeof reply);
        memcpy(reply + reply_len, p, n);
        reply_len += n;
        if (!out.more) break;
        if (between && k == between_at) between();
        const uint8_t *next = NULL;
        n = out.more(NULL, 0, &next);
        p = next;
    }
    reply[reply_len] = 0;
}

static const char *q(const char *line) {
    run(line);
    while (reply_len && reply[reply_len - 1] == '\n') reply[--reply_len] = 0;
    return (const char *)reply;
}

static int err(void) { return scpi_error_pop(); }
static void clear_errors(void) {
    while (scpi_error_pop()) {
    }
}

// WAV:FRAM?'s first preamble: its points and xinc
static void frame_pre(long *points, double *xinc) {
    const char *nl = strchr((const char *)reply + 11, '\n');  // "#9" and nine digits, "seq,n\n"
    *points = 0;
    *xinc = 0;
    if (!nl || strncmp(nl + 1, "CHAN", 4) != 0) return;
    char line[200];
    const char *e = strchr(nl + 1, '\n');
    size_t len = e ? (size_t)(e - nl - 1) : 0;
    memcpy(line, nl + 1, len < sizeof line ? len : sizeof line - 1);
    line[len < sizeof line ? len : sizeof line - 1] = 0;
    char *f[12];
    int nf = 0;
    for (char *s = strtok(line, ","); s && nf < 12; s = strtok(NULL, ",")) f[nf++] = s;
    if (nf < 6) return;
    *points = atol(f[3]);
    *xinc = atof(f[5]);
}

// ---- tests ----

// Where WAV:VIEW?'s CH1 crosses LEVEL volts nearest t = 0, in columns after it, as tools/viewcheck.py reads it
static double view_crossing(double level) {
    run("WAV:VIEW? 300");
    const char *nl = strchr((const char *)reply + 11, '\n');
    double xinc, x0, yinc, yorg, best = 1e9;
    if (!nl || sscanf(nl + 1, "CHAN1,0,1,300,1,%lf,%lf,0,%lf,%lf", &xinc, &x0, &yinc, &yorg) != 4) return best;
    const uint8_t *b = (const uint8_t *)strchr(nl + 1, '\n') + 1;
    double was = 0;
    for (int c = 0; c < 300; c++) {
        double v = ((b[2 * c] + b[2 * c + 1]) / 2.0 - yorg - 128) * yinc - level;
        double at = x0 / xinc + c - (c && v > was ? v / (v - was) : 0);
        if (c && was < 0 && v >= 0 && fabs(at) < fabs(best)) best = at;
        was = v;
    }
    return best;
}

// The view's time axis: an edge crosses the trigger level at t = 0, at every timebase, position and level, whether the
// record's pass has been drawn (the gateware's 600 points) or not yet (the record read for the view). With the sin(x)/x
// curve a little beside it: the trigger's own crossing (ACQ_FRAC) stays the straight line's between two samples
static void view_axis(void) {
    static const struct {
        int tb, h;
    } at[] = {{0, 0}, {2, 0}, {2, 37}, {3, -50}, {4, 25}, {7, 0}};
    off[1] = (int8_t)(fpga_read(0x66) >> 8);  // taken out of half B: matched halves, so the edge is straight
    square = true;
    sig[0].on = true;
    sig[1].on = false;
    scope_set_display(2, false);
    run("ACQ:MDEP 8000");
    enum { TBS = sizeof at / sizeof *at };
    for (unsigned r = 0; r < 2 * TBS; r++) {
        unsigned k = r % TBS;
        bool lines = r < TBS;
        CHECK(scope_set_sinc(!lines));
        scope_set_timebase(at[k].tb);
        scope_set_hoff(at[k].h);
        double lo = 1e9, hi = -1e9;
        for (int n = 0; n < 8; n++) {
            scope_set_trigger_uv(-222000 + 63000 * n);
            scope_set_sweep(SCOPE_SWEEP_SINGLE);
            scope_run(true);
            uint64_t end = gw_time_ns() + 100000000U;
            while (!stopped() && gw_time_ns() < end) scope_poll();
            CHECK(stopped() && !(fpga_read(0xD0) & 0x40));
            static int8_t read_rec[SCOPE_SCREEN_POINTS], drawn[SCOPE_SCREEN_POINTS];
            scope_read_screen(1, read_rec, SCOPE_SCREEN_POINTS);
            while (n == 7 && !(fpga_read(0xD0) & 0x40) && gw_time_ns() < end) gw_run_us(50);
            CHECK(gw_time_ns() < end);
            scope_read_screen(1, drawn, SCOPE_SCREEN_POINTS);
            CHECK(memcmp(read_rec, drawn, sizeof drawn) == 0);  // the record read gives what the gateware draws
            double c = view_crossing((int8_t)(fpga_read(0x31) & 0xFF) * 0.008);  // 200 mV/div, 25 counts
            if (getenv("GW_DEBUG")) printf("  %.3f, drawn %d\n", c, (fpga_read(0xD0) & 0x40) != 0);
            lo = c < lo ? c : lo;
            hi = c > hi ? c : hi;
        }
        printf("view at tb %d, position %d, %s: the edge at %+.2f to %+.2f columns\n", at[k].tb, at[k].h, lines ? "lines" : "curve", lo, hi);
        // A count of the edge is 0.24 ns: 1.2 columns at 5 ns, 0.3 at 20 (a half more for the sample grid); 1 us: the
        // whole edge lies within a column
        double most = at[k].tb == 0 ? 1.0 : at[k].tb == 2 ? 0.45 : at[k].tb == 7 ? 0.7 : 0.3;
        // The curve is up to 0.6 ns from the line at the foot of this edge, whose corner it rounds
        if (!lines && at[k].tb < 5) most += 0.4 / (0.04 * (double)scope_timebase_ns((unsigned)at[k].tb));
        CHECK(lo > -most && hi < most);
    }
    square = false;
}

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    sc.ch1.range = 4, sc.ch1.uv = 200000;
    sc.ch2.range = 4, sc.ch2.uv = 200000;
    scope_init();
    scope_set_depth(8000);  // a set length: the timebases' own rates, which this test computes with
    CHECK(scope_hw == &scope_hw_fh);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};  // what a part that sets none runs on
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    gw_adc_source(adc, NULL);
    scope_set_source(1);
    scope_set_edge(false);
    scope_set_trigger_uv(0);
    scpi_init("SER", "1");
    static uint32_t inject;
    zoyi_scpi_register("0", &inject);
    osc_scpi_register();
}

static void trigger_words(void) {
    clear_errors();
    CHECK(!strcmp(q(":TRIG:COUP?"), "DC") && fpga_read(0x30) == 0);
    q(":TRIG:COUP LFReject");
    CHECK(err() == 0 && !strcmp(q(":TRIG:COUP?"), "LFR") && fpga_read(0x30) == 9U << 8);
    q(":TRIG:COUP AC");
    q("TRIG:EDGE:SLOP EITHer");
    q("TRIG:EDGE:NREJ ON");
    CHECK(err() == 0 && !strcmp(q(":TRIG:COUP?"), "AC") && !strcmp(q("TRIG:EDGE:SLOP?"), "EITH"));
    CHECK(fpga_read(0x30) == (21U << 8 | 2U) && fpga_read(0x32) == 24);
    q(":TRIG:COUP HFR");
    CHECK(err() == -224);
    q(":TRIG:COUP DC");
    q("TRIG:EDGE:SLOP POS");
    q("TRIG:EDGE:NREJ OFF");
    CHECK(err() == 0 && fpga_read(0x30) == 0 && fpga_read(0x32) == 12);
    scope_hw = &scope_hw_stock;  // refused before anything is written
    q(":TRIG:COUP LFR");
    CHECK(err() == -241);
    q("TRIG:EDGE:SLOP EITH");
    CHECK(err() == -241);
    scope_hw = &scope_hw_fh;
    CHECK(!strcmp(q(":TRIG:COUP?"), "DC") && !strcmp(q("TRIG:EDGE:SLOP?"), "POS"));
}

// ACQ:INT:STAT? against ACQ_MODE's bits 1:0 (2 interleaved), running, whatever the length, mode and timebase
static void interleave(void) {
    static const char *const modes[] = {"8000 set", "whole memory", "peak", "high resolution", "averages"};
    static const int tbs[] = {0, 8, 9, 10, 11, 13, 19, 24};  // 5 ns ... 100 ms/div, which rolls
    unsigned ran = 0;
    q("RUN");
    for (unsigned m = 0; m < sizeof modes / sizeof *modes; m++) {
        if (m == 0) scope_set_acq(SCOPE_ACQ_SAMPLE), scope_set_depth(8000);
        else if (m == 1) scope_set_depth(65536);
        else scope_set_acq(m == 2 ? SCOPE_ACQ_PEAK : m == 3 ? SCOPE_ACQ_HRES : SCOPE_ACQ_AVG);
        for (unsigned k = 0; k < 2 * sizeof tbs / sizeof *tbs; k++) {
            scope_set_display(2, k & 1);
            scope_set_timebase(tbs[k / 2]);
            uint16_t mode = fpga_read(0x11);
            bool on = (mode & 3) == 2, roll = (mode & 0x40) != 0;
            int active = -1, why = -1;
            CHECK(sscanf(q("ACQ:INT:STAT?"), "%d,%d", &active, &why) == 2 && active == on);
            CHECK(why == (on ? 0 : (k & 1 ? 8 : 4) | (roll ? 16 | 4 : 0)));
            if (active != on) printf("%s, timebase %d: ACQ_MODE %04X, %d,%d\n", modes[m], tbs[k / 2], mode, active, why);
            ran += on;
        }
    }
    printf("interleaved in %u of 80 settings\n", ran);
    CHECK(ran > 5);
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_depth(8000);
}

// ACQ:MDEP with a stored record shown: judged by the next capture's format, ? the shown record's length
static void mdep(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    scope_set_display(2, true);
    scope_set_timebase(9);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    uint64_t end = gw_time_ns() + 200000000U;
    while (!stopped() && gw_time_ns() < end) scope_poll();
    struct scope_window w;
    scope_window(&w);
    CHECK(stopped() && w.len == 8000);
    clear_errors();
    q("ACQ:MDEP 4000");
    CHECK(err() == 0 && scope_depth() == 4000 && strcmp(q("ACQ:MDEP?"), "8000") == 0);
    q("ACQ:MDEP 8000");  // longer than the length set: taken, though ? just said it
    CHECK(err() == 0 && scope_depth() == 8000);
    q("ACQ:MDEP 16384");  // what two channels' running record holds: the whole memory
    CHECK(err() == 0 && scope_depth() == 65536 && strcmp(q("ACQ:MDEP?"), "8000") == 0);
    q("ACQ:MDEP 8000");  // the shown record's, given back: later ones stay long
    CHECK(err() == 0 && scope_depth() == 65536);
    q("ACQ:MDEP 40000");  // two channels hold 32768: refused, the length as it was
    CHECK(err() == -222 && scope_depth() == 65536);
    scope_window(&w);
    CHECK(w.len == 8000);  // the stored record stays as it is
    scope_set_display(2, false);
    q("ACQ:MDEP 40000");
    CHECK(err() == 0 && scope_depth() == 65536 && strcmp(q("ACQ:MDEP?"), "8000") == 0);
    q("RUN;:TRIG:SWE AUTO;:ACQ:MDEP 8000");
    CHECK(err() == 0 && scope_depth() == 8000 && strcmp(q("ACQ:MDEP?"), "8000") == 0);
}

// ACQ:MDEP? against the points WAV:PRE? gives of the record read then, and given back: nothing changes or restarts
// (after: the length set then; another than before is taken, as a new length)
static void told(const char *what, long want, uint32_t after) {
    clear_errors();
    long mdep = atol(q("ACQ:MDEP?")), points = 0;
    char back[32];
    snprintf(back, sizeof back, "ACQ:MDEP %ld", mdep);
    unsigned cmds = n_cmds;
    uint32_t was = scope_depth();
    q(back);
    bool kept = (n_cmds == cmds || was != after) && scope_depth() == after && err() == 0;
    const char *pre = q("WAV:SNAP;:WAV:POIN 0;:WAV:PRE?");
    sscanf(pre, "%*d,%*d,%ld", &points);
    long held = atol(q("ACQ:MDEP?"));  // while the read holds the record
    q("WAV:SNAP");
    printf("ACQ:MDEP? %s: %ld, the record %ld\n", what, mdep, points);
    CHECK(kept && mdep == want && points == want && held == want && err() == 0);
}

static void mdep_told(void) {
    static const char *const names[] = {"sample", "peak", "high resolution"};
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};
    sig[1] = (struct sig){.period = 191, .amp = 60, .on = true};
    q("RUN;:TRIG:SWE AUTO;:TIM:SCAL 1e-5;:ACQ:MDEP 65536;:WAV:SOUR CHAN1");
    CHECK(scope_depth() == 65536);
    for (int acq = 0; acq < 3; acq++) {
        for (int two = 0; two < 2; two++) {
            long single = acq == 2 ? 8000 : two ? 32768 : 65536, running = acq == 2 ? 8000 : single / 2;
            char what[64];
            scope_set_display(2, two);
            CHECK(scope_set_acq((enum scope_acq)acq));
            scope_set_sweep(SCOPE_SWEEP_AUTO);
            snprintf(what, sizeof what, "%s, %d channels, running", names[acq], two + 1);
            run_ms(5);
            told(what, running, 65536);
            run_ms(5);
            q("STOP");
            CHECK(stopped());
            told("stopped", running, 65536);
            scope_set_sweep(SCOPE_SWEEP_SINGLE);  // under way: the one the read waits for
            told("a Single under way", single, 65536);
            uint64_t end = gw_time_ns() + 200000000U;
            while (!stopped() && gw_time_ns() < end) scope_poll();
            CHECK(stopped());
            told("a Single's", single, 65536);
        }
    }
    scope_set_acq(SCOPE_ACQ_SAMPLE);  // stopped: the record shown stays what is read
    told("stopped, the mode changed", 8000, 65536);
    // A shorter length set: given back it stays; where a running record of the whole memory is no longer, that again
    // (a host's 8000, then high resolution and the 8000 read there: sample mode stayed at 8000 until power-off)
    q("RUN;:TRIG:SWE AUTO;:ACQ:MDEP 8000");
    told("sample, 8000 set", 8000, 8000);
    CHECK(scope_set_acq(SCOPE_ACQ_HRES));
    told("high resolution, 8000 set", 8000, 65536);
    CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE));
    scope_set_display(2, false);
    q("ACQ:MDEP 16384");
    told("one channel, 16384 set", 16384, 16384);
    scope_set_display(2, true);
    told("two channels, 16384 set", 16384, 65536);
    // A WAV:STOP from sample mode's record, in a shorter one of high resolution
    CHECK(scope_set_acq(SCOPE_ACQ_HRES));
    run_ms(5);  // its first capture is under way: the old record is gone by then
    q("WAV:STAR 1;:WAV:STOP 32768;:WAV:SNAP");
    run("WAV:DATA?");
    CHECK(err() == 0 && strncmp((const char *)reply, "#48000", 6) == 0 && reply_len == 6 + 8000);
    q("WAV:SNAP;:WAV:STOP 65536");
    CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE));
    scope_set_display(2, false);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    q("ACQ:MDEP 8000");
    scope_set_timebase(9);
}

// After a timebase or length change, WAV:FRAM? and WAV:DATA? describe the record the lease takes, not the one before
static void after_change(void) {
    scope_set_timebase(9);
    scope_set_display(2, true);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_run(true);
    run_ms(5);
    q("WAV:STAR 1;:WAV:POIN 0;:WAV:SOUR CHAN1");
    clear_errors();
    long points;
    double xinc;
    run("WAV:FRAM?");
    frame_pre(&points, &xinc);
    CHECK(points == 8000 && fabs(xinc - 8e-9) < 1e-15);  // 5 us/div, two channels: 125 MS/s
    q("TIM:SCAL 1e-5");  // 10 us/div: 62.5 MS/s
    run("WAV:FRAM?");
    frame_pre(&points, &xinc);
    printf("WAV:FRAM? after 10 us/div: %ld points, xinc %.3g s\n", points, xinc);
    CHECK(err() == 0 && points == 8000 && fabs(xinc - 16e-9) < 1e-15);
    q("WAV:SNAP;:ACQ:MDEP 16384");
    run("WAV:DATA?");
    printf("WAV:DATA? after ACQ:MDEP 16384: %.7s, %zu bytes\n", (const char *)reply, reply_len);
    CHECK(err() == 0 && strncmp((const char *)reply, "#516384", 7) == 0 && reply_len == 7 + 16384);
    q("WAV:SNAP;:ACQ:MDEP 8000");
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

// WAV:DATA?'s block of a whole record as the stream: its values (held by the lease), and their bytes
static void whole_block(const char *what, unsigned len, double per) {
    char head[16];
    snprintf(head, sizeof head, "#5%u", len);
    CHECK(err() == 0 && strncmp((const char *)reply, head, 7) == 0 && reply_len == 7 + len);
    for (uint32_t a = 0; a < len; a += DEEP_LEN) {
        unsigned n = len - a < DEEP_LEN ? len - a : DEEP_LEN;
        CHECK(deep_read_at(1, rec + a, a, n) == (int)n);
    }
    unsigned same = 0;
    for (unsigned i = 0; i < len; i++) same += reply[7 + i] == wav_byte(rec[i]);
    unsigned bad = match(0, len, per);
    printf("WAV:DATA? of %s: %u of %u values differ from the stream\n", what, bad, len);
    CHECK(same == len && bad == 0);
}

// One channel at 1 ms/div: running, half the ring (DIV 62, 16 ms a record), read while captures follow each other; a
// Single's 64K (DIV 31): asked 3 ms into the capture, which wrote over the shown record, the lease's pause waits for it
static void data_running(void) {
    scope_set_display(2, false);
    scope_set_timebase(16);
    q("ACQ:MDEP 65536");
    q("WAV:SNAP");
    run_ms(60);
    into_next_capture(3000);
    run("WAV:DATA?");
    whole_block("the whole memory, running", 32768, 62);
    q("WAV:SNAP");
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    filling(3000);
    run("WAV:DATA?");
    whole_block("a Single's 64K", 65536, 31);
    q("WAV:SNAP");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    q("ACQ:MDEP 8000");
    scope_set_timebase(9);
}

// Review of 316c12f7: during a Stop that waits for a 64K capture a read answers NAN at once (no pause is allowed
// before it ends, so a wait would be for nothing); once stopped, the Stop's record
static void read_while_stopping(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};
    scope_set_display(2, false);
    scope_set_timebase(16);
    q("ACQ:MDEP 65536");
    q("WAV:SNAP");
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    filling(1000);
    q("STOP");
    struct scope_info si;
    scope_info(&si);
    CHECK(si.running && si.stopping);
    clear_errors();
    uint64_t t0 = gw_time_ns();
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -230);
    uint64_t took = gw_time_ns() - t0;
    printf("WAV:DATA? while a Stop waits: NAN after %.3f ms\n", (double)took / 1e6);
    CHECK(took < 1000000U);
    uint64_t end = gw_time_ns() + 40000000U;
    while (!stopped() && gw_time_ns() < end) run_ms(1);
    run("WAV:DATA?");
    CHECK(stopped() && err() == 0 && strncmp((const char *)reply, "#565536", 7) == 0 && reply_len == 7 + 65536);
    q("WAV:SNAP;:ACQ:MDEP 8000");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(9);
}

// Review of 87afb7f9: a lease that found no record held the pause for good. Normal after a Single's 64K, whose record
// its first capture writes over, the signal gone: a host
// asking WAV:DATA? again and again gets NAN while the scope runs on, so it records again once the signal is back. Then
// a second STOP drops a capture (no record); RUN at 8K in Normal with no signal: the pause finds none, holds none.
static void lease_no_record(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};
    scope_set_display(2, false);
    scope_set_timebase(16);
    q("ACQ:MDEP 65536");
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    run_ms(60);
    CHECK(stopped() && scope_has_record());
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    filling(3000);  // the capture under way wrote over the record: none is shown
    sig[0].on = false;
    run_ms(20);
    clear_errors();
    for (int k = 0; k < 4; k++) {
        CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -230 && !scope_paused());
        CHECK(strcmp(q("WAV:SEQ?"), "NAN") == 0 && err() == -230 && !scope_paused());
        run_ms(5);
    }
    sig[0].on = true;
    run_ms(40);
    run("WAV:DATA?");
    printf("Normal, the signal back: %.7s, %zu bytes\n", (const char *)reply, reply_len);
    CHECK(err() == 0 && strncmp((const char *)reply, "#532768", 7) == 0 && reply_len == 7 + 32768);
    q("WAV:SNAP");
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    filling(3000);
    q("STOP");
    struct scope_info si;
    scope_info(&si);
    CHECK(si.running && si.stopping);
    q("STOP");
    scope_poll();
    CHECK(stopped() && !scope_has_record());
    q("ACQ:MDEP 8000");
    sig[0].on = false;
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    clear_errors();
    CHECK(strcmp(q("WAV:DATA?"), "NAN") == 0 && err() == -230 && !scope_paused() && !stopped());
    sig[0].on = true;
    run_ms(10);
    run("WAV:DATA?");
    CHECK(err() == 0 && strncmp((const char *)reply, "#48000", 6) == 0 && reply_len == 6 + 8000);
    q("WAV:SNAP");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_timebase(9);
}

// WAV:VIEW?'s or WAV:FRAM?'s block: the axis and the first channel's data, the second's behind it
struct block {
    int nch, type;
    long points;
    double xinc, xorig;
    const uint8_t *data;
};

static bool block_of(const char *line, struct block *b) {
    int at = 0, n = 0;
    run(line);
    const char *s = (const char *)reply;
    if (sscanf(s, "#9%*9c%*u,%d\n%n", &b->nch, &at) != 1 || !at) return false;
    for (int i = 0; i < b->nch; i++, at += n) {
        n = 0;
        if (sscanf(s + at, "CHAN%*d,0,%d,%ld,1,%lf,%lf,0,%*f,%*f,128\n%n", &b->type, &b->points, &b->xinc, &b->xorig, &n) != 4 || !n) return false;
    }
    b->data = reply + at;
    return reply_len == (size_t)at + (size_t)b->nch * ((size_t)b->points << b->type);
}

// Stopped, WAV:VIEW? of ten divisions against the same record: every bucket is the extremes of the columns its samples
// fall in (the columns and their axis: the whole record's reply), so it holds its samples' own (two counts for the
// readout's rounding); a window past the screen gets the columns
static void view_window(void) {
    static const struct {
        int tb, h;
        bool two;
    } at[] = {{4, 0, false}, {4, 37, true}, {7, 0, true}, {7, 120, false}, {9, -120, true}, {11, 0, false}};
    static uint8_t cols[1200], view[4096], record[65536 + 8];
    sig[0] = (struct sig){.period = 2777, .amp = 90, .on = true};
    sig[1] = (struct sig){.period = 1913, .amp = 60, .on = true};
    scope_set_trigger_uv(0);
    q("RUN;:TRIG:SWE NORM;:ACQ:MDEP 8000;:WAV:SNAP;:WAV:POIN 0;:WAV:SOUR CHAN1");
    for (unsigned k = 0; k < sizeof at / sizeof *at; k++) {
        scope_set_display(2, at[k].two);
        scope_set_timebase(at[k].tb);
        scope_set_hoff(at[k].h);
        q("RUN");
        run_ms(scope_fresh_ms() + 5);
        q("STOP");
        uint64_t stop_by = gw_time_ns() + 200000000U;
        while (!stopped() && gw_time_ns() < stop_by) scope_poll();
        CHECK(stopped());
        q("WAV:STAR 1;:WAV:STOP 8000;:WAV:SNAP");
        struct block c, v;
        CHECK(block_of("WAV:VIEW? 300", &c) && c.points == 300 && c.nch == 1 + at[k].two);
        memcpy(cols, c.data, (size_t)c.nch * 600);
        double xi = 0, xo = 0;
        long len = 0;
        run("WAV:PRE?");
        CHECK(sscanf((const char *)reply, "0,0,%ld,1,%lf,%lf", &len, &xi, &xo) == 3 && len == 8000);
        run("WAV:DATA?");
        CHECK(reply_len == 6 + 8000);
        memcpy(record, reply + 6, 8000);
        long trig = lround(-xo / xi), span = lround(250 * c.xinc / xi), first = trig - lround((0.5 - at[k].h / 300.0) * (double)span);
        char line[64];
        snprintf(line, sizeof line, "WAV:STAR %ld;:WAV:STOP %ld", first + 1, first + span);
        q(line);
        CHECK(block_of("WAV:VIEW? 1024", &v) && v.nch == c.nch && v.type == 1);
        memcpy(view, v.data, (size_t)v.nch * 2 * (size_t)v.points);
        long stride = (span + 1023) / 1024;
        CHECK(v.points == (span + stride - 1) / stride && fabs(v.xinc / (xi * (double)stride) - 1) < 1e-8);
        CHECK(lround((double)first - v.xorig / xi) == trig);
        unsigned bad = 0, out = 0;
        for (long b = 0; b < v.points * v.nch; b++) {
            long n = b % v.points, s0 = n * stride, s1 = s0 + stride < span ? s0 + stride - 1 : span - 1;
            const uint8_t *from = cols + (b >= v.points ? 600 : 0);
            bool same = false;
            for (int side = -1; side <= 1; side += 2) {  // a sample on the edge of two columns is in either
                int lo = 255, hi = 0;
                int c0 = (int)floor((v.xorig + ((double)s0 + side * 1e-3) * xi - c.xorig) / c.xinc + 0.5);
                int c1 = (int)floor((v.xorig + ((double)s1 + side * 1e-3) * xi - c.xorig) / c.xinc + 0.5);
                for (int i = c0 < 0 ? 0 : c0; i <= c1 && i < 300; i++) {
                    lo = from[2 * i] < lo ? from[2 * i] : lo;
                    hi = from[2 * i + 1] > hi ? from[2 * i + 1] : hi;
                }
                same = same || (view[2 * b] == lo && view[2 * b + 1] == hi);
            }
            bad += !same;
            for (long i = s0; b < v.points && i <= s1; i++) out += record[first + i] + 2 < view[2 * b] || record[first + i] > view[2 * b + 1] + 2;
        }
        printf("view of samples %ld to %ld at tb %d, position %d, %d channels: %ld buckets, %u wrong, %u samples outside\n", first,
               first + span - 1, at[k].tb, at[k].h, v.nch, v.points, bad, out);
        CHECK(bad == 0 && out == 0);
        snprintf(line, sizeof line, "WAV:STAR %ld", first >= span ? first + 1 - span : 1L);  // past the left edge
        q(line);
        CHECK(block_of("WAV:VIEW? 1024", &v) && v.points == 300 && v.xinc == c.xinc && v.xorig == c.xorig);
        CHECK(memcmp(v.data, cols, (size_t)c.nch * 600) == 0);
    }
    scope_set_hoff(0);
}

// The sin(x)/x curve: WAV:VIEW? gives the columns on the screen (test_gw_curve holds those to the filter and the panel),
// before the pass that draws them too; with Linear others; WAV:DATA? and WAV:PRE? the same samples either way
static void view_curve(void) {
    static const unsigned tbs[] = {0, 2, 3};  // 5, 20, 50 ns/div
    static uint8_t view[2][1200], data[2][16000];
    static char pre[2][256];
    sig[0] = (struct sig){.period = 7, .amp = 90, .on = true};
    sig[1] = (struct sig){.period = 9, .amp = 60, .on = true};
    scope_set_trigger_uv(0);
    q("RUN;:TRIG:SWE NORM;:ACQ:MDEP 8000;:WAV:SNAP;:WAV:POIN 0;:WAV:SOUR CHAN1;:WAV:STAR 1;:WAV:STOP 8000");
    for (unsigned k = 0; k < 6; k++) {
        int nch = 1 + (k > 2);
        CHECK(scope_set_sinc(true));
        scope_set_display(2, nch == 2);
        scope_set_timebase(tbs[k % 3]);
        q("RUN");
        run_ms(scope_fresh_ms() + 5);
        q("STOP");
        uint64_t stop_by = gw_time_ns() + 200000000U;
        while (!stopped() && gw_time_ns() < stop_by) scope_poll();
        CHECK(stopped());
        unsigned off = 0;
        for (int lines = 0; lines < 2; lines++) {
            CHECK(scope_set_sinc(!lines) && fpga_read(0xDD) == !lines);
            struct block b;
            CHECK(block_of("WAV:VIEW? 300", &b) && b.points == 300 && b.nch == nch);
            memcpy(view[lines], b.data, (size_t)nch * 600);
            run_ms(40);
            CHECK(fpga_read(0xD0) & 0x40);
            CHECK(block_of("WAV:VIEW? 300", &b) && !memcmp(view[lines], b.data, (size_t)nch * 600));
            for (int ch = 1; ch <= nch; ch++) {
                int8_t pts[600];
                CHECK(scope_read_screen(ch, pts, 600) == 600);
                for (unsigned c = 0; c < 300; c++)
                    off += view[lines][600 * (ch - 1) + 2 * c] != wav_byte(pts[2 * c + 1]) || view[lines][600 * (ch - 1) + 2 * c + 1] != wav_byte(pts[2 * c]);
            }
            run("WAV:PRE?");
            CHECK(reply_len < sizeof pre[0]);
            memcpy(pre[lines], reply, sizeof pre[0]);
            run("WAV:DATA?");
            CHECK(reply_len == 6 + 8000);
            memcpy(data[lines], reply, reply_len);
            q("WAV:SNAP");
        }
        unsigned other = 0;
        for (int c = 0; c < nch * 600; c++) other += abs(view[0][c] - view[1][c]) > 4;
        printf("tb %u, %d channels: %u columns not the screen's, %u bytes other than with Linear\n", tbs[k % 3], nch, off, other);
        CHECK(off == 0 && other > 50 && !strcmp(pre[0], pre[1]) && !memcmp(data[0], data[1], 8006));
    }
    scope_set_sinc(true);
    scope_set_display(2, false);
    scope_set_timebase(9);
}

// CH1's volts in the block's last preamble, highest and lowest; b a value a byte or (min, max) pairs
static void block_volts(const uint8_t *b, size_t n, double yinc, double yorg, double *lo, double *hi) {
    *lo = 1e9, *hi = -1e9;
    for (size_t i = 0; i < n; i++) {
        double v = (b[i] - yorg - 128) * yinc;
        *lo = fmin(*lo, v), *hi = fmax(*hi, v);
    }
}

// Channel > Fine: the samples count in the range's volts, whatever the V/div shown, so WAV:'s preambles, the readings and
// the level agree at a fine one with its position, running and stopped, also with another V/div set after the Stop
static void fine_vdiv(void) {
    sig[0] = (struct sig){.period = 2777, .amp = 60, .on = true};
    scope_set_display(2, false);
    scope_set_timebase(9);
    q("TRIG:SWE NORM;:ACQ:MDEP 8000;:WAV:SNAP;:WAV:POIN 0;:WAV:SOUR CHAN1;:WAV:STAR 1;:WAV:STOP 8000");
    CHECK(scope_set_vdiv_vernier(1, true));
    q("CHAN1:SCAL 0.15;:CHAN1:OFFS 0.06");
    CHECK(sc.ch1.uv == 150000 && sc.ch1.range == 4 && sc.ch1.pos == 10 && fabs(atof(q("CHAN1:SCAL?")) - 0.15) < 1e-9 &&
          fabs(atof(q("CHAN1:OFFS?")) - 0.06) < 1e-9);
    q("TRIG:EDGE:LEV 0.1");
    double level = atof(q("TRIG:EDGE:LEV?"));
    CHECK(fabs(level - 0.096) < 1e-9);  // whole counts of 200 mV/div, 8 mV
    q("RUN");
    for (int k = 0; k < 3; k++) {
        run_ms(scope_fresh_ms() + 5);
        if (k == 1) {
            q("STOP");
            uint64_t stop_by = gw_time_ns() + 200000000U;
            while (!stopped() && gw_time_ns() < stop_by) scope_poll();
            CHECK(stopped());
        }
        if (k == 2) q("CHAN1:SCAL 0.083;:CHAN1:OFFS 0");
        run_ms(20);
        struct scope_meas m;
        double hi = 0, lo = 0, vhi, vlo, dhi, dlo, yinc = 0, yorg = 0, d[8];
        char f;
        scope_measure(1, &m);
        CHECK(oscfmt_measure_value(OSCFMT_MAX, &m, &hi, &f) && oscfmt_measure_value(OSCFMT_MIN, &m, &lo, &f));
        run("WAV:VIEW? 300");
        const char *nl = strchr((const char *)reply + 11, '\n');
        CHECK(nl && sscanf(nl + 1, "CHAN1,0,1,300,1,%lf,%lf,0,%lf,%lf", &d[0], &d[1], &yinc, &yorg) == 4);
        block_volts((const uint8_t *)strchr(nl + 1, '\n') + 1, 600, yinc, yorg, &vlo, &vhi);
        CHECK(fabs(yinc / (0.2 * 3 / 80) - 1) < 1e-6);
        run("WAV:PRE?");
        CHECK(sscanf((const char *)reply, "0,0,8000,1,%lf,%lf,0,%lf,%lf", &d[0], &d[1], &yinc, &yorg) == 4);
        run("WAV:DATA?");
        CHECK(reply_len == 6 + 8000);
        block_volts(reply + 6, 8000, yinc, yorg, &dlo, &dhi);
        size_t at = (size_t)lround(-d[1] / d[0]);  // the trigger's sample: the level, within a sample's slope and a code
        double cross = (reply[6 + at] - yorg - 128) * yinc;
        printf("%s: readings %.3f to %.3f V, WAV:VIEW? %.3f to %.3f, WAV:DATA? %.3f to %.3f, %.3f at the trigger of %.3f\n",
               k == 0 ? "running" : k == 1 ? "stopped" : "stopped, at 83 mV/div", lo, hi, vlo, vhi, dlo, dhi, cross, level);
        CHECK(fabs(vhi - hi) < 0.013 && fabs(vlo - lo) < 0.013 && fabs(dhi - hi) < 0.013 && fabs(dlo - lo) < 0.013 && hi - lo > 0.8);
        CHECK(fabs(cross - level) < 0.02);
        if (k) CHECK(fabs(view_crossing(level)) < 0.6);
        q("WAV:SNAP");
    }
    CHECK(scope_set_vdiv_vernier(1, false));
    q("CHAN1:SCAL 0.2");
    clear_errors();
}

// Running, the trigger falls up to 2 samples apart from record to record: WAV:FRAM? and WAV:VIEW? keep the trigger's
// whole sample WAV:PRE? told, as a panel reckons it, and WAV:FRAM?'s samples and axis stay the record's own
static void steady_origin(void) {
    static uint8_t frame[2048], record[65536 + 8];
    sig[0] = (struct sig){.period = 37.317, .amp = 80, .on = true};
    sig[1].on = false;
    scope_set_display(2, false);
    q("RUN;:TRIG:SWE NORM;:ACQ:MDEP 8000;:WAV:POIN 0;:WAV:SOUR CHAN1");
    static const int tbs[] = {4, 7, 11};
    for (unsigned k = 0; k < sizeof tbs / sizeof *tbs; k++) {
        scope_set_timebase(tbs[k]);
        run_ms(scope_fresh_ms() + 5);
        double xi = 0, xo = 0, lo = 1e9, hi = -1e9;
        q("WAV:SNAP");
        run("WAV:PRE?");
        CHECK(sscanf((const char *)reply, "0,0,%*d,1,%lf,%lf", &xi, &xo) == 2);
        long trig = lround(-xo / xi), first = trig - 100, moved = 0, wrong = 0;
        char line[64];
        snprintf(line, sizeof line, "WAV:STAR %ld;:WAV:STOP %ld", first + 1, first + 200);
        for (int n = 0; n < 24; n++) {
            struct block b;
            q("WAV:SNAP");
            run_ms(scope_fresh_ms() + 2);
            q(line);
            moved += !block_of("WAV:VIEW? 1024", &b) || b.points != 200 || lround((double)first - b.xorig / xi) != trig;
            moved += !block_of("WAV:FRAM?", &b) || b.points != 200 || lround((double)first - b.xorig / xi) != trig;
            memcpy(frame, b.data, 200);
            struct scope_window w;
            scope_window(&w);
            long from = lround(w.trig + b.xorig / xi);  // where the frame's axis puts it in the record
            lo = w.trig < lo ? w.trig : lo;
            hi = w.trig > hi ? w.trig : hi;
            q("WAV:STAR 1;:WAV:STOP 8000");
            run("WAV:DATA?");
            memcpy(record, reply + 6, 8000);
            wrong += from < 0 || from + 200 > 8000 || memcmp(frame, record + from, 200) != 0;
        }
        printf("origin at tb %d: the record's trigger at %.2f to %.2f, told %ld; %ld replies elsewhere, %ld frames not the record's\n",
               tbs[k], lo, hi, trig, moved, wrong);
        CHECK(moved == 0 && wrong == 0);
        CHECK(lround(hi) > lround(lo));  // it did move
    }
    q("WAV:SNAP;:TRIG:SWE AUTO");
}

// ---- WAV:POIN's point modes over long records (points_long) ----

static int8_t rec2[65536];

// The leased record of CH, read back whole in record buffers
static void read_back(int ch, int8_t *dst, uint32_t len) {
    for (uint32_t a = 0; a < len; a += DEEP_LEN) {
        unsigned n = len - a < DEEP_LEN ? len - a : DEEP_LEN;
        CHECK(deep_read_at(ch, dst + a, a, n) == (int)n);
    }
}

// One channel's points P (TYPE, POINTS, XINC, XORIG from its preamble) of an N-sample window asked as POIN points,
// against its record R read back: STR the stride's first byte, PEAK each bucket's min and max byte, MEAN those and the
// mean of (byte - 128) x 256 truncated toward zero, as ASKED allows. The points that differ; *SWING the means' span over
// the bytes'.
static unsigned points_bad(const uint8_t *p, int type, long points, double xinc, double xorig, const int8_t *r, uint32_t n,
                           uint32_t poin, int asked, double *swing) {
    struct scope_window w;
    scope_window(&w);
    long first = lround(w.trig + xorig * w.rate_hz), stride = lround(xinc * w.rate_hz), end = first + (long)n;
    long want_stride = ((long)n + (long)poin - 1) / (long)poin;
    int most = stride >= 4 ? 2 : stride >= 2 ? 1 : 0, want_type = asked < most ? asked : most;  // MEAN needs 4 a bucket, PEAK 2
    if (stride != want_stride || points != ((long)n + stride - 1) / stride || type != want_type || first < 0 ||
        end > (long)w.len) {
        printf("  window: first %ld stride %ld (%ld) points %ld type %d in %u\n", first, stride, want_stride, points, type, w.len);
        return (unsigned)points + 1U;
    }
    unsigned bad = 0;
    int blo = 255, bhi = 0, mlo = INT16_MAX, mhi = INT16_MIN;
    for (long k = 0; k < points; k++) {
        long a = first + k * stride, b = a + stride < end ? a + stride : end;
        int lo = 255, hi = 0, sum = 0;
        for (long i = a; i < b; i++) {
            int v = wav_byte(r[i]);
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
            sum += v - 128;
        }
        int mean = sum * 256 / (int)(b - a);
        blo = lo < blo ? lo : blo;
        bhi = hi > bhi ? hi : bhi;
        const uint8_t *q = p + (k << type);
        if (type == 0) {
            bad += q[0] != wav_byte(r[a]);
            continue;
        }
        bad += q[0] != lo || q[1] != hi;
        if (type == 2) {
            int got = (int16_t)(q[2] | q[3] << 8);
            bad += got != mean;
            mlo = got < mlo ? got : mlo;
            mhi = got > mhi ? got : mhi;
        }
    }
    *swing = type == 2 && bhi > blo ? (mhi - mlo) / 256.0 / (bhi - blo) : 1;
    return bad;
}

static const char *const point_modes[] = {"STR", "PEAK", "MEAN"};

// The leased record of CH into rec or rec2, read back once a record (WAV:SEQ? names it)
static void record_of(int ch) {
    static long seen[2] = {-1, -1};
    long seq = atol(q("WAV:SEQ?"));
    struct scope_window w;
    scope_window(&w);
    if (seq != seen[ch - 1]) read_back(ch, ch == 1 ? rec : rec2, w.len);
    seen[ch - 1] = seq;
}

// The checks of one channel's points; TYPE from their bytes
static void judge(const char *cmd, const char *what, int ch, const uint8_t *p, size_t bytes, long points, double xinc,
                  double xorig, uint32_t n, uint32_t poin, int m) {
    int type = points && bytes == (size_t)points ? 0 : bytes == 2 * (size_t)points ? 1 : bytes == 4 * (size_t)points ? 2 : -1;
    double swing = 0;
    unsigned bad = points_bad(p, type, points, xinc, xorig, ch == 1 ? rec : rec2, n, poin, m, &swing);
    printf("%s %s of %s, CH%d: %ld points of type %d, %u wrong, the means' swing %.3f of the samples'\n", cmd,
           point_modes[m], what, ch, points, type, bad, swing);
    CHECK(bad == 0 && swing > 0.9);
}

// WAV:DATA? of CH in the point modes of MODES (bit WAV_*), all of one lease: an N-sample window as POIN points
static void data_modes(const char *what, int ch, uint32_t n, uint32_t poin, unsigned modes) {
    char line[96];
    snprintf(line, sizeof line, "WAV:SNAP;:WAV:SOUR CHAN%d;:WAV:POIN %u", ch, poin);
    q(line);
    long points = 0;
    double xinc = 0, xorig = 0;
    run("WAV:PRE?");
    CHECK(sscanf((const char *)reply, "0,%*d,%ld,1,%lf,%lf", &points, &xinc, &xorig) == 3);
    record_of(ch);
    for (int m = 0; m < 3; m++) {
        if (!(modes & 1U << m)) continue;
        snprintf(line, sizeof line, "WAV:POIN:MODE %s", point_modes[m]);
        q(line);
        run("WAV:DATA?");
        int d = reply[1] - '0';
        size_t bytes = d > 0 && d < 9 ? (size_t)atol((const char *)reply + 2) : 0;
        CHECK(err() == 0 && reply[0] == '#' && bytes && reply_len == 2 + (size_t)d + bytes);
        judge("WAV:DATA?", what, ch, reply + 2 + d, bytes, points, xinc, xorig, n, poin, m);
    }
}

// WAV:FRAM? in the point modes of MODES: every channel's points
static void frame_modes(const char *what, int nch, uint32_t n, uint32_t poin, unsigned modes) {
    static uint8_t frame[2 * 65536];
    for (int m = 0; m < 3; m++) {
        if (!(modes & 1U << m)) continue;
        char line[96];
        snprintf(line, sizeof line, "WAV:POIN %u;:WAV:POIN:MODE %s", poin, point_modes[m]);
        q(line);
        struct block b = {0};
        bool ok = block_of("WAV:FRAM?", &b) && b.nch == nch;
        CHECK(ok);
        if (!ok) continue;
        size_t bytes = reply_len - (size_t)(b.data - reply);
        memcpy(frame, b.data, bytes < sizeof frame ? bytes : sizeof frame);
        for (int ch = 1; ch <= b.nch; ch++) {
            record_of(ch);
            judge("WAV:FRAM?", what, ch, frame + (size_t)(ch - 1) * (bytes / (size_t)nch), bytes / (size_t)nch, b.points, b.xinc, b.xorig, n, poin, m);
        }
    }
}

#define ALL_MODES 7U
#define MEAN_ONLY (1U << WAV_MEAN)

// Session 4 (2026-12-20) on the scope: a Single's 64K at 200 us/div, WAV:POIN 1024 in MEAN mode, a 1 kHz triangle on
// CH1. Every point of STR, PEAK and MEAN, read in pieces, against the record read back, and the means over the triangle's
// swing: a Single's 64K (whole, the first half as that WAV:STOP 32768 left it, a window whose pieces and last bucket
// are cut short, MEAN at 4 samples a bucket), 32K running, two channels' Single; WAV:DATA? and WAV:FRAM?
static void points_long(void) {
    sig[0] = (struct sig){.period = 125000, .amp = 50, .on = true};  // 1 kHz, 2 divisions either way
    sig[1] = (struct sig){.period = 87500, .amp = 30, .phase = 0.3, .on = true};
    triangle = true;
    scope_set_display(2, false);
    clear_errors();
    q("TIM:SCAL 2e-4;:TRIG:EDGE:SLOP POS;:TRIG:SWE AUTO;:RUN;:ACQ:MDEP 65536;:SING");
    CHECK(err() == 0);
    uint64_t end = gw_time_ns() + 100000000U;
    while (!stopped() && gw_time_ns() < end) run_ms(1);
    struct scope_window w;
    scope_window(&w);
    CHECK(stopped() && w.len == 65536);
    q("WAV:STAR 1;:WAV:STOP 65536");
    data_modes("a Single's 64K", 1, 65536, 1024, ALL_MODES);
    q("WAV:STOP 32768");
    data_modes("a Single's 64K to 32768", 1, 32768, 1024, MEAN_ONLY);
    q("WAV:STAR 1001;:WAV:STOP 50003");
    data_modes("a Single's 64K, 1001 to 50003", 1, 49003, 1000, MEAN_ONLY);
    q("WAV:STAR 1;:WAV:STOP 16384");
    data_modes("a Single's 64K to 16384", 1, 16384, 4096, MEAN_ONLY);
    q("WAV:STOP 65536");
    frame_modes("a Single's 64K", 1, 65536, 1024, MEAN_ONLY);
    q("TRIG:SWE AUTO;:RUN");
    run_ms(5);
    scope_window(&w);
    CHECK(!stopped() && w.len == 32768);
    data_modes("32K running", 1, 32768, 1024, ALL_MODES);  // STOP 65536 is cut to the record's end
    scope_set_display(2, true);
    q("SING");
    end = gw_time_ns() + 100000000U;
    while (!stopped() && gw_time_ns() < end) run_ms(1);
    scope_window(&w);
    CHECK(stopped() && w.len == 32768);
    data_modes("two channels' Single", 2, 32768, 1024, MEAN_ONLY);
    frame_modes("two channels' Single", 2, 32768, 1024, ALL_MODES);
    q("WAV:SNAP;:WAV:POIN 0;:WAV:POIN:MODE STR;:ACQ:MDEP 8000;:TRIG:SWE AUTO");
    triangle = false;
    scope_set_display(2, false);
    scope_set_timebase(9);
}

// ---- a key between the pieces of a reply (review of v0.18.0..86d46ed) ----

static void b_none(void) {}
static void b_range(void) { scope_set_range_ch(1, 6); }
static void b_far_range(void) { scope_set_range_ch(1, 4); }  // the attenuator's line moves: captures wait for it
static void b_pos(void) { scope_set_pos(2, 20); }
static void b_edge(void) { scope_set_edge(SCOPE_EDGE_FALL); }
static void b_timebase(void) { scope_timebase_step(); }
static void b_play(void) { scope_run(false); }
static void b_play2(void) {
    scope_run(false);
    scope_run(true);
}

static const struct bkey {
    const char *what;
    void (*act)(void);
    bool play;           // the Run/Stop key: the lease isn't told
    bool kept, kept_on;  // one record all the same; also where it is read as the acquisition runs
} bkeys[] = {{"no setting", b_none, false, true, true},      {"V/div", b_range, false, true, false},
             {"V/div over the attenuator", b_far_range, false, true, true}, {"position", b_pos, false, true, false},
             {"edge", b_edge, false, true, false},           {"timebase", b_timebase, false, false, false},
             {"Stop", b_play, true, true, false},            {"Stop, Run", b_play2, true, false, false}};
static const struct bkey *bkey;
static uint32_t blen, bkeys_ms = 3;  // the record's length; the time passed after the key

// The held record's CH2 read before the key acts, then time for later captures
static void b_key(void) {
    read_back(2, rec2, blen);
    if (!bkey->play) zoyi_scpi_key();
    bkey->act();
    run_ms(bkeys_ms);
    zoyi_scpi_poll(board_millis());
}

// WAV:FRAM? of both channels' whole records of LEN values at timebase TB with each key before piece AT; ON: segments
// or an average, both read as they run (an average moves on between the channels: only its 128s and error are judged)
static void b_frames(const char *what, unsigned tb_i, uint32_t len, int at, bool on) {
    bool avg = scope_acq() == SCOPE_ACQ_AVG;
    blen = len;
    for (unsigned i = 0; i < sizeof bkeys / sizeof *bkeys; i++) {
        bkey = &bkeys[i];
        if (at > 2 && bkey->act != b_none && bkey->act != b_timebase) continue;  // in CH2's pieces: one kept, one not
        scope_set_range_ch(1, 5);
        scope_set_pos(2, 0);
        scope_set_edge(SCOPE_EDGE_RISE);
        scope_set_timebase(tb_i);
        scope_run(true);
        into_next_capture(0);  // a record is in, the attenuators' rest over
        clear_errors();
        between = b_key;
        between_at = at;
        run("WAV:FRAM?");
        between = NULL;
        bool sent = reply_len > 2 * len && reply_len < 2 * len + 400;
        if (!sent) printf("%s, a key between (%s): %zu bytes, %.60s, error %d\n", what, bkey->what, reply_len, (const char *)reply, err());
        CHECK(sent);
        if (!sent) continue;
        const uint8_t *two = reply + reply_len - len;
        uint32_t good = 0, blank = 0, before = (uint32_t)at * DEEP_LEN > len ? (uint32_t)at * DEEP_LEN - len : 0;
        while (good < len && two[good] == wav_byte(rec2[good])) good++;
        while (blank < len && two[len - 1 - blank] == 128) blank++;
        bool kept = on ? bkey->kept_on : bkey->kept;
        int e = err();
        struct scope_info si;
        scope_info(&si);
        bool same = kept ? good == len && e == 0 : blank >= len - before && e == -230;
        if (avg) same = kept || bkey->act == b_play ? blank < 100 && e == 0 : blank == len && e == -230;
        else if (on && bkey->act == b_play) same = good == len ? e == 0 : blank == len && e == -230;  // the last one may be it
        bool runs = si.running == (bkey->act != b_play) && !scope_paused();
        if (!same || !runs) printf("%s, a key between (%s): %u of CH2's %u its record's, %u blank, error %d\n", what, bkey->what, good, len, blank, e);
        CHECK(same && runs && err() == 0);
        q("WAV:SNAP");
    }
}

static void between_channels(void) {
    sig[0] = (struct sig){.period = 277, .amp = 100, .on = true};
    sig[1] = (struct sig){.period = 361.7, .amp = 60, .on = true};  // against CH1's trigger another phase each record
    scope_set_display(2, true);
    q("WAV:SNAP;:WAV:STAR 1;:WAV:STOP 65536;:WAV:POIN 0;:WAV:POIN:MODE STR;:ACQ:MDEP 8000");
    scope_set_sweep(SCOPE_SWEEP_NORMAL);  // Auto's reads wait out its own trigger's 100 ms
    b_frames("8000 values", 9, 8000, 1, false);
    q("ACQ:MDEP 32768");
    b_frames("the whole memory", 9, 16384, 2, false);  // in CH1's pieces, then in CH2's
    b_frames("the whole memory", 9, 16384, 4, false);
    q("ACQ:MDEP 8000");
    CHECK(scope_set_acq(SCOPE_ACQ_AVG));
    b_frames("an average", 9, 8000, 1, true);
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    if (scope_can_segments()) {
        scope_set_timebase(14);  // 200 us/div: a segment is read before the four others are in
        bkeys_ms = 14;  // a segment or two more
        scope_set_segments_n(1);
        scope_set_segments(true);
        struct scope_window w;
        run_ms(20);
        CHECK(deep_hold());
        scope_window(&w);
        deep_resume(true);
        printf("segments of %u values\n", w.len);
        b_frames("segments", 14, w.len, w.len > DEEP_LEN ? 2 : 1, true);
        scope_set_segments(false);
        bkeys_ms = 3;
    }
    CHECK(scope_can_segments());
    // Right after RUN, no poll between: a running record, both channels its own
    scope_set_timebase(9);
    scope_run(true);
    into_next_capture(0);
    scope_run(false);
    run_ms(1);
    q("RUN");
    clear_errors();
    bkey = &bkeys[0];
    blen = 8000;
    between = b_key;
    between_at = 1;
    run("WAV:FRAM?");
    between = NULL;
    unsigned bad = 0;
    for (unsigned i = 0; i < 8000 && reply_len > 16000; i++) bad += reply[reply_len - 8000 + i] != wav_byte(rec2[i]);
    CHECK(reply_len > 16000 && bad == 0 && err() == 0);
    q("WAV:SNAP");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_display(2, false);
    scope_set_timebase(9);
}

struct part {
    const char *name;
    void (*run)(void);
};

static const struct part parts[] = {
    {"trigger_words", trigger_words},
    {"interleave", interleave},
    {"mdep", mdep},
    {"mdep_told", mdep_told},
    {"after_change", after_change},
    {"data_running", data_running},
    {"read_while_stopping", read_while_stopping},
    {"lease_no_record", lease_no_record},
    {"view_axis", view_axis},
    {"view_window", view_window},
    {"view_curve", view_curve},
    {"fine_vdiv", fine_vdiv},
    {"steady_origin", steady_origin},
    {"points_long", points_long},
    {"between_channels", between_channels},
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
        uint64_t c = gw_clocks();
        parts[i].run();
        printf("%s: %llu clocks\n", parts[i].name, (unsigned long long)(gw_clocks() - c));
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS : (unsigned)argc - 1U));  // a name that fits none would pass for nothing
    CHECK(gw_bus_errors() == 0);
    printf("%llu clocks (%.2f ms model time)\n", (unsigned long long)gw_clocks(), (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
