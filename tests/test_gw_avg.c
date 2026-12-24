// Averaging (Acquire > Mode Average), scope.c and scope_hw_fh.c on our gateware's Verilated core, on the quick model: a
// noisy sine's record has less noise by about the root of N, running and as a Single, which stops with N captures in,
// with its edges where they were; a change starts it again, a Stop keeps what is in, a reader doesn't disturb it.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "gw_model.h"
#include "test_rand.h"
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

static bool older;  // FEATURES reads without averaging
uint16_t fpga_read(uint8_t index) { return index == 0x0F && older ? gw_read(index) & 0x5FU : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (older) CHECK(index != 0x28 && !(index == 0x11 && (value & 0x200)));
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

// ---- the ADC: a sine a channel, or a square, with white noise but for the half of its swing about the middle, so
// that every capture triggers at the same place ----

static double period = 613.3, amp = 60;
static int noise = 8, half_b, level;  // noise: +- as many counts, all as likely; level: a steady signal's, with amp 0
static bool square;

static int8_t at(double t, double a, double p) {
    double s = sin(2 * M_PI * fmod(t, p) / p);
    double v = level + a * (square ? (s >= 0 ? 1 : -1) : s);
    if (noise && (fabs(s) >= 0.5 || square || !a)) v += (double)((int)(test_rand() % 2001U) - 1000) / 1000 * noise;
    return (int8_t)lround(v > 127 ? 127 : v < -127 ? -127 : v);
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double t = (double)clock;
    s->a_rise = s->a_fall = (uint8_t)at(t, amp, period);
    s->b_rise = s->b_fall = (uint8_t)(sc.ch2.on ? at(t, amp / 2, period / 2) : at(t + 0.5, amp, period) + half_b);
}

// The noise of one capture, in counts of its record
static double noise_rms(void) { return noise / sqrt(3) * sqrt(2.0 / 3) * fpga_read(0x64) / 1024.0; }

static double trig_level(void) { return 10 * fpga_read(0x64) / 1024.0; }  // the comparator sees the raw samples

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    sc.ch1.range = 6, sc.ch1.uv = 1000000;
    sc.ch2.range = 3, sc.ch2.uv = 100000;
    scope_init();
    CHECK(scope_hw == &scope_hw_fh);
    scope_set_range_ch(1, 4);
    scope_set_range_ch(2, 4);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    fpga_write(0x02, 1);  // the MCU's layer clear: the traces below show
    for (unsigned k = 0; k < 19200; k++) fpga_write(0x01, 0);
    fpga_write(0x02, 0);
    fpga_write(0xC2, 0xF800);  // CH1
    period = 613.3, amp = 60, noise = 8, level = 0;
    square = false;
    gw_adc_source(adc, NULL);
    scope_set_display(2, false);
    scope_set_pos(1, 0);  // as changes() may have left them
    scope_set_input(1, SCOPE_IN_DC);
    scope_set_bwl(1, false);
    scope_set_hoff(0);
    scope_set_trigger_uv(81000);  // 10 counts at 200 mV/div
    scope_set_timebase(7);        // 1 us/div
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    half_b = -(int8_t)(fpga_read(0x66) >> 8);
}

static void poll_us(uint32_t us) {
    uint64_t end = gw_time_ns() + (uint64_t)us * 1000U;
    while (gw_time_ns() < end) scope_poll();
}
static void poll_frames(uint32_t n) {
    uint32_t f = gw_panel_frames();
    while (gw_panel_frames() < f + n) scope_poll();
}

static bool finish(uint32_t ms) {  // polls until stopped
    struct scope_info si;
    uint64_t end = gw_time_ns() + (uint64_t)ms * 1000000U;
    do scope_poll(), scope_info(&si);
    while (si.running && gw_time_ns() < end);
    return !si.running;
}

static unsigned count(void) { return fpga_read(0x29); }

// ---- the record's 16 bits, against the sine ----

static double words[8000];

static unsigned read_words(int ch) {  // in counts
    struct scope_window w;
    scope_window(&w);
    unsigned step = sc.ch2.on ? 2 : 1;
    fpga_write(0x70, (uint16_t)(ch == 2));
    for (unsigned i = 0; i < w.len; i++) {
        words[i] = (int16_t)fpga_read(0x71) / 256.0;
        if (step == 2) fpga_read(0x71);
    }
    return w.len;
}

// The sine fitted: what is left of the noise, its amplitude, and how far its crossing lies from the trigger, in values
struct fit { double rms, amp, off; };
static struct fit fit(int ch, double p, double lev) {
    struct scope_window w;
    scope_window(&w);
    unsigned n = read_words(ch);
    double turn = 2 * M_PI * 125e6 / w.rate_hz / p, s = 0, c = 0, m = 0, e = 0;
    unsigned whole = (unsigned)(floor(n * turn / (2 * M_PI)) * 2 * M_PI / turn);
    for (unsigned i = 0; i < whole; i++) s += words[i] * sin(turn * i), c += words[i] * cos(turn * i), m += words[i];
    s *= 2.0 / whole, c *= 2.0 / whole, m /= whole;
    for (unsigned i = 0; i < whole; i++) {
        double d = words[i] - m - s * sin(turn * i) - c * cos(turn * i);
        e += d * d;
    }
    double v = m + s * sin(turn * w.trig) + c * cos(turn * w.trig);
    double k = turn * (s * cos(turn * w.trig) - c * sin(turn * w.trig));
    return (struct fit){.rms = sqrt(e / whole), .amp = sqrt(s * s + c * c), .off = (v - lev) / k};
}

// Running: settled after a few times N, the noise down by the root of 2N - 1; the first picture is the first capture
static void run(void) {
    boot();
    noise = 8;
    CHECK(scope_can_average() && scope_averages() == SCOPE_AVG_LOG2);
    for (unsigned log2n = 1; log2n <= 5; log2n++) {
        CHECK(scope_set_averages(log2n) && scope_set_acq(SCOPE_ACQ_AVG) && scope_averages() == log2n);
        CHECK(fpga_read(0x28) == log2n && (fpga_read(0x11) & 0x3FF) == 0x202);  // interleaved, neither Auto nor REPEAT
        poll_us(300 + (200U << log2n));
        struct scope_info si;
        scope_info(&si);
        CHECK(si.running && si.state == SCOPE_TRIG && count() >= 1U << log2n && scope_busy_ms() == 0);
        double gain = fpga_read(0x64) / 1024.0, was = noise_rms();
        struct fit f = fit(1, period, trig_level());
        printf("%2ux: %u captures, noise %.2f of %.2f counts, down %.1f times; amplitude %.2f, trigger %.2f off\n",
               1U << log2n, count(), f.rms, was, was / f.rms, f.amp, f.off);
        double root = sqrt((2U << log2n) - 1);
        CHECK(was / f.rms > 0.8 * root && was / f.rms < 1.15 * root);
        CHECK(fabs(f.amp / (60 * gain) - 1) < 0.02 && fabs(f.off) < 1);
        struct scope_window w;
        scope_window(&w);
        CHECK(w.len == 8000 && !w.peak && scope_depth_format() == 8000);
    }
    // Its picture: on the panel within a frame or two, and the readings with it
    poll_frames(3);
    struct scope_meas m;
    scope_measure(1, &m);
    int8_t pts[SCOPE_SCREEN_POINTS];
    CHECK(scope_read_screen(1, pts, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS);
    double gain = fpga_read(0x64) / 1024.0;
    printf("on the panel: TRACE_CTRL %04X, maximum %d, minimum %d, %.1f and %.1f expected\n", fpga_read(0xD0), m.max,
           m.min, 60 * gain, -60 * gain);
    CHECK((fpga_read(0xD0) & 0xC8) == 0x40);  // drawn, neither LIVE nor held
    CHECK(abs(m.max - (int)lround(60 * gain)) <= 1 && abs(m.min + (int)lround(60 * gain)) <= 1);
    unsigned red = 0;
    const uint16_t *px = gw_panel_frame();
    for (int x = 12; x < 311; x++) {
        unsigned h = 0;
        for (int y = 20; y < 220; y++) h += px[y * 320 + x] == 0xF800;
        red += h > 0;
    }
    CHECK(red > 290);
}

// Single: N captures, then it stops by itself; AVG_COUNT says N, and nothing moves after
static void single(void) {
    boot();
    CHECK(scope_set_acq(SCOPE_ACQ_AVG));
    for (unsigned k = 0; k < 4; k++) {
        bool two = k & 1;
        unsigned log2n = 2 + k;
        scope_set_display(2, two);
        scope_set_averages(log2n);
        scope_set_sweep(SCOPE_SWEEP_SINGLE);
        CHECK(fpga_read(0x28) == (0x100U | log2n));
        CHECK(finish(60) && count() == 1U << log2n);
        double was = noise_rms();
        struct fit f = fit(1, period, trig_level());
        printf("Single, %u channels, %ux: noise down %.1f times, trigger %.2f values off\n", two ? 2 : 1, 1U << log2n,
               was / f.rms, f.off);
        CHECK(was / f.rms > 0.75 * sqrt(1U << log2n) && fabs(f.off) < 1);
        if (two) {
            f = fit(2, period / 2, 0);
            CHECK(fabs(f.amp / (30 * fpga_read(0x65) / 1024.0) - 1) < 0.03);
        }
        poll_us(2000);
        CHECK(count() == 1U << log2n && scope_has_record());
    }
    // Its captures wait for triggers; what is in shows meanwhile, and a Stop keeps it
    scope_set_display(2, false);
    scope_set_averages(5);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    while (count() < 3) scope_poll();
    amp = 0;
    poll_us(1000);
    struct scope_info si;
    scope_info(&si);
    unsigned n = count();
    CHECK(si.running && n >= 3 && n < 32 && scope_has_record() && scope_busy_ms() == 0 && sc.layers == 3);
    scope_run(false);
    scope_info(&si);
    CHECK(!si.running && !si.stopping && scope_has_record() && fit(1, period, trig_level()).amp > 50);
}

// A Stop at any moment: at once, the record whole and still after it; the first average not in: it waits for it
static void stops(void) {
    boot();
    noise = 3;
    CHECK(scope_set_acq(SCOPE_ACQ_AVG) && scope_set_averages(4));
    static double was[8000];
    for (unsigned k = 0; k < 24; k++) {
        bool two = k % 3 == 2;
        scope_set_display(2, two);
        scope_run(true);
        poll_us(1000);
        gw_run_clocks((uint64_t)(test_rand() % 40000));
        scope_run(false);
        struct scope_info si;
        scope_info(&si);
        CHECK(!si.running && scope_has_record());
        unsigned n = read_words(1), c = count(), moved = 0;
        memcpy(was, words, n * sizeof was[0]);
        poll_us(400);
        read_words(1);
        for (unsigned i = 0; i < n; i++) moved += was[i] != words[i];
        struct fit f = fit(1, period, trig_level());
        if (moved || c != count() || f.rms > 1.2 || fabs(f.off) > 1)
            printf("stop %u: %u words moved, %u then %u captures, noise %.2f, %.2f off\n", k, moved, c, count(), f.rms,
                   f.off);
        CHECK(!moved && c == count() && c >= 4 && f.rms < 1.2 && fabs(f.off) <= 1);
    }
    scope_set_display(2, false);
    scope_run(true);
    scope_run(false);  // no poll between: nothing is in yet
    struct scope_info si;
    scope_info(&si);
    CHECK(si.running && si.stopping);
    CHECK(finish(5) && scope_has_record() && count() >= 1);
}

// Every change starts it again, so no average mixes two setups; reads and a host's lease don't
static void changes(void) {
    boot();
    noise = 2;
    CHECK(scope_set_acq(SCOPE_ACQ_AVG) && scope_set_averages(5));
    poll_us(5000);
    for (unsigned k = 0; k < 9; k++) {
        unsigned before = count();
        CHECK(before > 8);
        switch (k) {
        case 0: CHECK(scope_set_pos(1, 8)); break;
        case 1: scope_set_trigger_uv(40000); break;
        case 2: CHECK(scope_set_hoff(6)); break;
        case 3: CHECK(scope_set_range_ch(2, 3)); break;  // the other channel's too
        case 4: CHECK(scope_set_input(1, SCOPE_IN_AC)); break;
        case 5: CHECK(scope_set_bwl(1, true)); break;
        case 6: CHECK(scope_set_averages(4)); break;
        case 7: CHECK(scope_clear_display()); break;
        default: CHECK(scope_set_timebase(8)); break;
        }
        unsigned now = count();
        if (now >= before) printf("change %u: %u captures in, then %u\n", k, before, now);
        CHECK(now < 2);
        poll_us(5000);
    }
    int8_t *rec = deep_buffer();
    unsigned before = count();
    CHECK(deep_hold());
    for (unsigned k = 0; k < 4; k++) {
        CHECK(deep_read(1, rec, 8000) == 8000);
        poll_us(200);
    }
    scope_deep_restore();
    unsigned held = count();
    deep_resume(true);
    poll_us(200);
    printf("a reader: %u captures before, %u during, %u after\n", before, held, count());
    CHECK(held > before && count() >= held);
    int top = -128;
    for (unsigned i = 0; i < 8000; i++) top = rec[i] > top ? rec[i] : top;
    CHECK(abs(top - (int)lround(60 * fpga_read(0x64) / 1024.0)) <= 2);
    // Off again: the captures follow by themselves as before
    CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE));
    poll_us(3000);
    CHECK((fpga_read(0x11) & 0x280) == 0x80 && scope_depth_format() == 32768);
}

// Auto without a signal: a capture replaces the average, so the screen follows; with one again it averages on
static void auto_waits(void) {
    boot();
    CHECK(scope_set_acq(SCOPE_ACQ_AVG));
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    poll_us(3000);
    struct scope_info si;
    scope_info(&si);
    CHECK(si.state == SCOPE_TRIG && count() > 8);
    amp = 0, level = 40;
    uint32_t wait = (uint32_t)(250U * (gw_ms_ns() / 1000U));  // Auto's 100 ms, twice
    poll_us(wait);
    scope_info(&si);
    struct scope_meas m;
    poll_frames(2);
    scope_measure(1, &m);
    printf("Auto, a steady 40 counts: %s, count %u, maximum %d\n", scope_state_name(si.state), count(), m.max);
    int want = 40 * fpga_read(0x64) / 1024;
    CHECK(si.state == SCOPE_AUTO && count() == 0 && abs(m.max - want) <= 9 && m.min > 20);
    amp = 60, level = 0;
    poll_us(3000);
    scope_info(&si);
    CHECK(si.state == SCOPE_TRIG && count() > 8);
}

// A square's edge keeps its time: no slower than one capture's, within the sample a capture is off
static void edges(void) {
    boot();
    square = true;
    noise = 3;
    period = 1277.9;
    CHECK(scope_set_acq(SCOPE_ACQ_AVG) && scope_set_averages(5));
    for (unsigned two = 0; two < 2; two++) {
        scope_set_display(2, two);
        poll_us(8000);
        scope_run(false);
        struct scope_window w;
        scope_window(&w);
        read_words(1);
        double top = 60 * fpga_read(0x64) / 1024.0;
        int t = (int)w.trig, lo = t, hi = t;
        while (lo > 0 && words[lo] > -0.8 * top) lo--;
        while (hi < 7999 && words[hi] < 0.8 * top) hi++;
        printf("%u channels: the edge takes %d values of %.0f ns, from %d before the trigger\n", two + 1, hi - lo,
               1e9 / w.rate_hz, t - lo);
        CHECK(hi - lo <= 3 && t - lo <= 2 && hi - t <= 2);
        scope_run(true);
    }
}

// At each kind of timebase: one channel interleaved and not, both, slow ones; a roll shows as without averaging
static void timebases(void) {
    boot();
    noise = 1;
    CHECK(scope_set_acq(SCOPE_ACQ_AVG));
    for (unsigned k = 0; k < 8; k++) {
        static const unsigned tbs[] = {0, 5, 10, 13};
        bool two = k & 1;
        unsigned tb = tbs[k / 2];
        period = tb == 0 ? 41.3 : tb == 13 ? 60011 : 613.3;
        scope_set_display(2, two);
        scope_set_timebase(tb);
        poll_us(tb == 13 ? 40000 : 6000);
        struct scope_window w;
        scope_window(&w);
        struct fit f = fit(1, period, trig_level());
        printf("timebase %u, %u channels: %u values at %.4g MS/s, mode %04X, %u captures, noise %.2f, %.2f off\n", tb,
               two ? 2 : 1, (unsigned)w.len, w.rate_hz / 1e6, fpga_read(0x11), count(), f.rms, f.off);
        CHECK(count() >= 2 && w.len == 8000 && f.rms < 1.5 && fabs(f.off) < 1.2);
        CHECK(w.rate_hz >= scope_timebase_rate_hz(tb) * 0.999 && w.rate_hz <= scope_timebase_rate_hz(tb) * 1.001);
    }
    CHECK(scope_set_roll(SCOPE_ROLL_ON) && scope_set_timebase(20));
    CHECK((fpga_read(0x11) & 0x240) == 0x40 && !(fpga_read(0x1A) & 0x20));
    scope_set_roll(SCOPE_ROLL_AUTO);
}

static void older_image(void) {
    boot();
    CHECK(scope_set_acq(SCOPE_ACQ_AVG));
    poll_us(1000);
    fpga_write(0x11, 0), fpga_write(0x28, 0);  // what the image loaded next starts with
    older = true;  // loaded while averaging: Sample then
    scope_restore();
    CHECK(!scope_can_average() && !scope_set_acq(SCOPE_ACQ_AVG) && !scope_set_averages(3));
    CHECK(scope_acq() == SCOPE_ACQ_SAMPLE);
    poll_us(2000);
    older = false;
}

int main(int argc, char **argv) {
    static const struct {
        const char *name;
        void (*run)(void);
    } parts[] = {{"run", run}, {"single", single}, {"stops", stops}, {"changes", changes}, {"auto", auto_waits},
                 {"edges", edges}, {"timebases", timebases}, {"older", older_image}};
    unsigned ran = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        bool want = argc < 2;
        for (int k = 1; k < argc; k++) want = want || !strcmp(argv[k], parts[i].name);
        if (!want) continue;
        ran++;
        parts[i].run();
        CHECK(gw_bus_errors() == 0);
        gw_close();
    }
    CHECK(ran == (argc < 2 ? sizeof parts / sizeof parts[0] : (unsigned)argc - 1U));
    printf("gw_avg: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
