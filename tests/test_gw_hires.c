// High resolution as CIC2 on our gateware's Verilated core (docs/gateware-cic.md): levels and full scale as in Sample
// mode, an edge at the same place, false signals and noise against the filter's formulas and against the mean, which a
// value in SCRATCH brings back; which filter each timebase takes, to 10 s/div; an image without the filter.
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

#define MEAN 0x4D4EU  // scope_hw_fh.c HRES_MEAN

static bool older;          // an image without FEATURES bit 14
static unsigned scratch_read, filter_bits;
void uart_link_poll(void) {}
uint16_t fpga_read(uint8_t index) {
    scratch_read += index == 0x09;
    return index == 0x0F && older ? gw_read(index) & 0xBFFFU : gw_read(index);
}
void fpga_write(uint8_t index, uint16_t value) {
    if (index == 0x18) filter_bits |= value & 0x0300U;
    if (index >= 0x64 && index <= 0x67) value = index == 0x66 ? 0 : index == 0x67 ? 0x7F7F : 1024;  // no vertical trims
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

// ---- the ADC: a level, a sine, a square or noise in counts, the same on both channels but for CH2's sign ----

enum { LEVEL, SINE, SQUARE, NOISE };
static struct {
    int kind;
    double period, amp, off, phase;  // clocks, counts, counts, turns
} sig;

static int value_at(double t) {
    double v = sig.off, ph = fmod(t / sig.period + sig.phase, 1.0);
    if (sig.kind == SINE) v += sig.amp * sin(2 * M_PI * ph);
    if (sig.kind == SQUARE) v += ph < 0.5 ? sig.amp : -sig.amp;
    if (sig.kind == NOISE) {  // even over +-amp, each clock's own
        uint64_t x = ((uint64_t)t + 1) * 0x9E3779B97F4A7C15U;
        x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9U;
        x = (x ^ x >> 27) * 0x94D049BB133111EBU;
        v += (double)((x ^ x >> 31) >> 11) / 9007199254740992.0 * (2 * sig.amp + 1) - sig.amp - 0.5;
    }
    v = v > 127 ? 127 : v < -128 ? -128 : v;
    return (int)lround(v);
}
static int other(int v) { return v == -128 ? 127 : -v; }

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    s->a_rise = s->a_fall = (uint8_t)value_at((double)clock);
    s->b_rise = s->b_fall = (uint8_t)(scope_two() ? other((int8_t)s->a_rise) : (int8_t)s->a_rise);
}

// ---- helpers ----

static bool stopped(void) {
    struct scope_info i;
    scope_info(&i);
    return i.state == SCOPE_STOP && !i.running;
}

static void single(bool force) {
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    uint64_t end = gw_time_ns() + 400000000U;
    while (!stopped() && gw_time_ns() < end) {
        scope_poll();
        if (force && (fpga_read(0x1A) & 7U) == 3U) scope_force_trigger();
    }
    CHECK(stopped());
}

static void two_passes(void) {
    uint32_t f0 = gw_panel_frames();
    uint64_t end = gw_time_ns() + 200000000U;
    while ((!(fpga_read(0xD0) & 0x40) || gw_panel_frames() < f0 + 3) && gw_time_ns() < end) gw_run_us(200);
    CHECK(gw_time_ns() < end);
}

static double samples(void) {  // a window's, a channel
    uint32_t div = gw_read(0x12) | (uint32_t)gw_read(0x13) << 16;
    return (double)div * ((gw_read(0x11) & 3U) == 0 ? 2 : 1);
}
static int order(void) { return 1 + (gw_read(0x18) >> 8 & 3); }
static double unit(void) { return ldexp(pow(samples(), order()), -(gw_read(0x18) & 63)); }  // a count in a word

static int8_t rec[2][8192];
static double word[2][8192];  // the record's words, in counts
static uint32_t len;
static struct scope_window win;

static void read_record(void) {
    scope_window(&win);
    len = win.len;
    CHECK(len <= 8192);
    for (int ch = 1; ch <= (scope_two() ? 2 : 1); ch++) {
        CHECK(deep_read_at(ch, rec[ch - 1], 0, len > DEEP_LEN ? DEEP_LEN : len) > 0);
    }
    if (!(gw_read(0x11) & 0x20)) return;
    gw_write(0x70, 0);
    for (uint32_t k = 0; k < len; k++)
        for (int c = 0; c < (scope_two() ? 2 : 1); c++) word[c][k] = (int16_t)gw_read(0x71) / unit();
}

static void take(enum scope_acq m, bool two, unsigned tb, bool force) {
    scope_set_acq(m);
    scope_set_display(2, two);
    scope_set_timebase(tb);
    single(force);
    read_record();
}

static void force_mean(bool on) {
    gw_write(0x09, on ? MEAN : 0);
    scope_set_acq(SCOPE_ACQ_SAMPLE);  // the next setup reads it
}

// ---- tests ----

static void boot(void) {
    CHECK(gw_open(NULL));
    while (gw_read(0x49) != 1) {}
    sc.ch1.range = 4, sc.ch1.uv = 200000;
    sc.ch2.range = 4, sc.ch2.uv = 200000;
    scope_init();
    CHECK(scope_hw == &scope_hw_fh);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    gw_adc_source(adc, NULL);
    scope_set_source(1);
    scope_set_edge(false);
    scope_set_trigger_uv(0);
    scope_set_roll(SCOPE_ROLL_OFF);
    CHECK(scope_set_depth(8000));
    CHECK(!(gw_read(0x18) & 0x300U) && !gw_read(0x09));
}

static int row_top(int k) {  // the highest row the panel's pass drew of a channel at mid-screen, by POINTS
    gw_write(0x94, (uint16_t)(k * 0x200 + 150));
    return (int8_t)(gw_read(0x95) >> 8);
}

// A level from rail to rail: each value and reading what Sample mode has, the trace on the same row
static void levels(void) {
    static const int at[] = {-128, -7, 1, 63, 127};
    static const unsigned tbs[] = {10, 13};
    scope_set_trigger_uv(0);
    for (unsigned t = 0; t < sizeof tbs / sizeof tbs[0]; t++) {
        for (int two = 0; two < 2; two++) {
            unsigned bad = 0;
            for (unsigned k = 0; k < sizeof at / sizeof at[0]; k++) {
                if (t && k % 2) continue;  // the longer records; the longest windows' in limits()
                sig.kind = LEVEL, sig.off = at[k], sig.period = 1000;
                int plain[2], reading[2][3];
                double shown[2];
                for (int m = 0; m < 2; m++) {
                    take(m ? SCOPE_ACQ_HRES : SCOPE_ACQ_SAMPLE, two, tbs[t], true);
                    two_passes();
                    for (int c = 0; c <= two; c++) {
                        struct scope_meas q;
                        scope_measure(c + 1, &q);
                        double row = gw_read((uint8_t)(0xD4 + c)) / 256.0 * (m ? unit() / 256 : 1);
                        if (!m) {
                            plain[c] = rec[c][4000];
                            reading[c][0] = q.max, reading[c][1] = q.min, reading[c][2] = q.avg_sum;
                            shown[c] = row;
                            continue;
                        }
                        for (uint32_t i = 0; i < len; i++) bad += rec[c][i] != plain[c] || fabs(word[c][i] - plain[c]) > 0.004;
                        bad += q.max != reading[c][0] || q.min != reading[c][1] || abs(q.avg_sum - reading[c][2]) > 2;
                        bad += fabs(row / shown[c] - 1) > 0.006 || (unit() == 256 && row_top(c) != plain[c]);
                    }
                    if (m) CHECK(order() == 2 && gw_read(0x11) & 0x20);
                }
            }
            printf("levels, %s, %d channels: window %.0f, %.1f a count, %u wrong\n", scope_timebase_name_of(tbs[t]), two + 1, samples(), unit(), bad);
            CHECK(bad == 0);
        }
    }
}

// Where the rise of a square of amp counts nearest the trigger stands, in clocks after the trigger's place. The values about it
// add up to the same but for the edge's place, whatever way the filter goes from one level to the other: exact for both
static double edge_at(bool words, double amp) {
    double best = 1e9, per = 125e6 / win.rate_hz;
    for (uint32_t k = 5; k + 4 < len; k++) {
        const double *v = &word[0][k];
        if ((words ? v[-1] : rec[0][k - 1]) >= 0 || (words ? v[0] : rec[0][k]) < 0) continue;
        double sum = 0;
        for (int j = -5; j <= 4; j++) sum += words ? v[j] : rec[0][(int)k + j];
        double x = ((double)k - 0.5 - sum / (2 * amp) - win.trig) * per;
        best = fabs(x) < fabs(best) ? x : best;
    }
    return best;
}

// An edge at the trigger: where Sample mode has it, to a sample; two values on its way at most, nothing over it
static void edges(void) {
    static const unsigned tbs[] = {10, 11, 13};
    for (unsigned t = 0; t < sizeof tbs / sizeof tbs[0]; t++) {
        for (int two = 0; two < 2; two++) {
            take(SCOPE_ACQ_HRES, two, tbs[t], true);  // stopped, a setup is only written by the next Single
            double n = samples(), worst[2] = {0, 0}, mean[2] = {0, 0};
            unsigned over = 0, slow = 0;
            sig.kind = SQUARE, sig.off = 0, sig.amp = 100, sig.period = 100 * n + 7.3;
            for (int m = 0; m < 2; m++) {
                force_mean(m == 0);
                for (int r = 0; r < 3; r++) {
                    sig.phase = r / 3.0;
                    take(SCOPE_ACQ_HRES, two, tbs[t], false);
                    CHECK(order() == m + 1);
                    double x = edge_at(true, 100);
                    worst[m] = fabs(x) > fabs(worst[m]) ? x : worst[m];
                    mean[m] += x / 3;
                    unsigned mid = 0;
                    for (uint32_t k = 0; k < len; k++) {
                        over += fabs(word[0][k]) > 100.01;
                        mid = fabs(word[0][k]) < 99.9 ? mid + 1 : 0;
                        slow += mid > (unsigned)m + 1;
                    }
                }
            }
            force_mean(false);
            take(SCOPE_ACQ_SAMPLE, two, tbs[t], false);
            double plain = edge_at(false, 100), step = 125e6 / win.rate_hz;
            printf("edges, %s, %d channels, window %.0f: mean %+.2f clocks, CIC2 %+.2f (worst %+.2f); Sample %+.1f of a step of %.0f\n",
                   scope_timebase_name_of(tbs[t]), two + 1, n, mean[0], mean[1], worst[1], plain, step);
            CHECK(over == 0 && slow == 0);
            CHECK(fabs(worst[1]) < 0.5 && fabs(plain) <= step);
            CHECK(fabs(mean[0] + (n - 1) / 2) < 0.5);  // the mean's middle is half a window later: its edge comes early
        }
    }
}

// The amplitude of a sine of f cycles a value in the words
static double tone(int c, double f) {
    double a[3][4] = {{0}};
    for (uint32_t k = 0; k < len; k++) {
        double x[3] = {1, cos(2 * M_PI * f * k), sin(2 * M_PI * f * k)};
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++) a[i][j] += x[i] * x[j];
            a[i][3] += x[i] * word[c][k];
        }
    }
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++) {
            double q = a[j][i] / a[i][i];
            for (int l = i; l < 4; l++) a[j][l] -= q * a[i][l];
        }
    double s = a[2][3] / a[2][2], co = (a[1][3] - a[1][2] * s) / a[1][1];
    return hypot(s, co);
}

static double gain(double f, double n, int k) { return pow(fabs(sin(M_PI * f) / (n * sin(M_PI * f / n))), k); }

// Tones as cycles a value: 0.1 is a true signal, the others fold; each as strong as the filter's formula has it
static void tones(void) {
    static const double f[] = {0.1, 0.9, 1.1, 1.75, 2.2};
    static const unsigned tbs[] = {11, 13};
    for (unsigned t = 0; t < sizeof tbs / sizeof tbs[0]; t++) {
        for (int two = 0; two < 2; two++) {
            take(SCOPE_ACQ_HRES, two, tbs[t], true);
            double n = samples();
            for (unsigned k = 0; k < sizeof f / sizeof f[0]; k++) {
                if (t && k % 2 == 0) continue;
                double got[2], want[2];
                for (int m = 0; m < 2; m++) {
                    force_mean(m == 0);
                    sig.kind = SINE, sig.off = 0, sig.amp = 120, sig.phase = 0.2, sig.period = n / f[k];
                    take(SCOPE_ACQ_HRES, two, tbs[t], true);
                    CHECK(order() == m + 1);
                    got[m] = tone(0, f[k]) / 120;
                    want[m] = gain(f[k], n, m + 1);
                    if (two) CHECK(fabs(tone(1, f[k]) / 120 - got[m]) < 0.0006);
                }
                printf("tones, %s, %d channels, %.2f cycles a value: mean %.1f dB (%.1f), CIC2 %.1f dB (%.1f)\n", scope_timebase_name_of(tbs[t]),
                       two + 1, f[k], 20 * log10(got[0]), 20 * log10(want[0]), 20 * log10(got[1]), 20 * log10(want[1]));
                for (int m = 0; m < 2; m++) CHECK(fabs(got[m] - want[m]) < 0.0015 + 0.004 * want[m]);
            }
        }
    }
    force_mean(false);
}

static double rms(void) {
    double s = 0, q = 0;
    for (uint32_t k = 0; k < len; k++) s += word[0][k], q += word[0][k] * word[0][k];
    return sqrt(q / len - s * s / len / len);
}

// White noise: 1 / N of its power through the mean, about 2 / 3 of that through CIC2
static void noise(void) {
    static const unsigned tbs[] = {12, 14, 16};
    for (unsigned t = 0; t < sizeof tbs / sizeof tbs[0]; t++) {
        double got[2], n = 1, in = sqrt((81.0 * 81.0 - 1) / 12);  // whole counts, -40 to 40
        for (int m = 0; m < 2; m++) {
            force_mean(m == 0);
            sig.kind = NOISE, sig.off = 0, sig.amp = 40, sig.period = 1000;
            take(SCOPE_ACQ_HRES, false, tbs[t], true);
            CHECK(order() == m + 1);
            n = samples();
            got[m] = rms();
            double want = in * (m ? sqrt((2 * n * n + 1) / 3) / n / sqrt(n) : 1 / sqrt(n));
            CHECK(fabs(got[m] / want - 1) < 0.05);
        }
        printf("noise, %s, window %.0f: %.2f counts in, mean %.3f, CIC2 %.3f\n", scope_timebase_name_of(tbs[t]), n, in, got[0], got[1]);
    }
    force_mean(false);
}

// Every timebase, one channel and two: CIC2 where the window has 3 to 2^20 - 1 samples, else the mean, never refused
static void limits(void) {
    static const uint32_t depths[] = {65536, 4000};
    unsigned cic = 0, sums = 0, bad = 0;
    sig.kind = LEVEL, sig.off = 0;
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_run(true);
    CHECK(scope_set_acq(SCOPE_ACQ_HRES));
    for (int d = 0; d < 2; d++) {
        CHECK(scope_set_depth(depths[d]));
        for (int roll = 0; roll < 2; roll++) {
            scope_set_roll(roll ? SCOPE_ROLL_AUTO : SCOPE_ROLL_OFF);
            for (int two = 0; two < 2; two++) {
                scope_set_display(2, two);
                for (unsigned tb = 10; tb < scope_timebase_count(); tb++) {
                    scope_set_timebase(tb);
                    scope_poll();
                    double n = samples();
                    bool fits = n >= 3 && n <= 1048575;
                    uint16_t st = gw_read(0x1A), sh = gw_read(0x18);
                    double u = unit();
                    bool ok = !(st & 0x20U) && (st & 7U) && order() == (fits ? 2 : 1) && u <= 256 && (u > 128 || !(sh & 63)) && (gw_read(0x11) & 0x20U);
                    // the trace's gain: a count is still a row
                    ok = ok && fabs(gw_read(0xD4) * u / 65536 - 1) < 0.01;
                    if (!ok) printf("limits, %s, %d channels: window %.0f, ACQ_SHIFT %04X, status %02X, unit %.2f\n",
                                    scope_timebase_name_of(tb), two + 1, n, sh, st, u);
                    bad += !ok, cic += fits, sums += !fits;
                }
            }
        }
    }
    printf("limits: %u setups with CIC2, %u with the mean, %u wrong\n", cic, sums, bad);
    CHECK(bad == 0 && cic > 100 && sums > 4);
    // The finest it has, and the longest windows: rolling, the values as they come
    CHECK(scope_set_depth(65536));
    scope_set_roll(SCOPE_ROLL_AUTO);
    for (int two = 0; two < 2; two++) {
        for (unsigned tb = 24; tb < 27; tb++) {
            sig.off = tb == 25 ? 127 : -100;
            scope_set_display(2, two);
            scope_set_timebase(tb);
            uint32_t c = 0;
            while (c < 8U << two) {
                scope_poll();
                c = gw_read(0x1E);
                gw_run_us(100);
            }
            scope_run(false);
            int8_t v[4] = {0};
            scope_window(&win);
            CHECK(win.roll && deep_read_at(1, v, win.len - 4, 4) == 4);
            printf("limits, %s, %d channels, rolling: window %.0f, ACQ_SHIFT %04X, %d %d %d %d\n", scope_timebase_name_of(tb), two + 1, samples(),
                   gw_read(0x18), v[0], v[1], v[2], v[3]);
            for (int k = 0; k < 4; k++) CHECK(v[k] == (int)sig.off);
            CHECK(order() == 2);
            scope_run(true);
        }
    }
    scope_set_display(2, false);
    scope_set_roll(SCOPE_ROLL_OFF);
}

// An image without the filter: the mean, as before, and SCRATCH not even read. Last: it starts the scope again
static void without(void) {
    older = true;
    scope_init();
    scope_settled();
    scratch_read = filter_bits = 0;
    gw_write(0x09, MEAN);
    sig.kind = SQUARE, sig.off = 0, sig.amp = 100, sig.period = 4000, sig.phase = 0;
    for (unsigned tb = 10; tb < 17; tb += 2) {
        take(SCOPE_ACQ_HRES, tb & 2, tb, false);
        CHECK(order() == 1 && len == 8000);
    }
    CHECK(filter_bits == 0 && scratch_read == 0);
    gw_write(0x09, 0);
}

static const struct {
    const char *name;
    void (*run)(void);
} parts[] = {{"levels", levels}, {"edges", edges}, {"tones", tones}, {"noise", noise}, {"limits", limits}, {"without", without}};
#define PARTS (sizeof parts / sizeof parts[0])

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    boot();
    unsigned ran = 0;
    for (unsigned i = 0; i < PARTS; i++) {
        bool wanted = argc < 2;
        for (int k = 1; k < argc; k++) wanted = wanted || !strcmp(argv[k], parts[i].name);
        if (!wanted) continue;
        parts[i].run();
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS : (unsigned)argc - 1U));
    CHECK(gw_bus_errors() == 0);
    printf("%.1f ms model time\n", (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
