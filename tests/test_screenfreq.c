// screenfreq.c on synthetic screens: the period of sines of known frequency at the screen's 300 columns, with noise,
// an offset, pairs, too few periods and too many.
#include <math.h>
#include <stdio.h>

#include "screenfreq.h"

static int failures, checks;

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

static unsigned seed = 12345;
static int noise(int amp) {
    seed = seed * 1103515245U + 12345U;
    return amp ? (int)((seed >> 16) % (unsigned)(2 * amp + 1)) - amp : 0;
}

// A sine of `period` columns, amplitude `amp` counts around `off`, phase in columns; returns the measured period
static bool measure(double period, int amp, int off, double phase, int noise_amp, float *cols) {
    struct sf f;
    sf_init(&f, off + amp, off - amp);
    for (int c = 0; c < 300; c++) {
        double v = off + amp * sin(6.283185307179586 * ((double)c + phase) / period);
        sf_push(&f, (int)lrint(v) + noise(noise_amp));
    }
    return sf_period(&f, SF_MIN_COLS, cols);
}

static void test_periods(void) {
    float p;
    // 40 MHz at 100 ns/div is 6.25 columns, at 20 ns/div 31.25, at 5 ns/div 125 (the screen holds 2.4 periods)
    // and 30 and 32 MHz at 100 ns/div 8.33 and 7.81 (the front end's -3 dB point is 32 MHz)
    static const double want[] = {6.25, 31.25, 125.0, 5.0, 149.0, 12.5, 8.3333, 7.8125};
    for (unsigned i = 0; i < sizeof want / sizeof want[0]; i++) {
        for (double ph = 0; ph < want[i]; ph += want[i] / 7) {
            bool ok = measure(want[i], 20, 0, ph, 0, &p);
            CHECK(ok && fabsf(p - (float)want[i]) < 0.02f * (float)want[i] + 0.1f, "period %g, phase %g: %g (%d)", want[i], ph,
                  (double)p, ok);
        }
    }
    CHECK(measure(6.25, 20, -37, 1.3, 1, &p) && fabsf(p - 6.25f) < 0.3f, "an offset and +-1 count of noise: %g", (double)p);
    CHECK(measure(31.25, 20, 40, 0, 1, &p) && fabsf(p - 31.25f) < 0.6f, "noise on a slower sine: %g", (double)p);
}

static void test_rejected(void) {
    float p;
    CHECK(!measure(3.0, 20, 0, 0, 0, &p), "3 columns a period: too few to tell");
    CHECK(!measure(4.0, 20, 0, 0, 0, &p), "4 columns: under the limit");
    CHECK(!measure(200.0, 20, 0, 0, 0, &p), "200 columns: under two periods on the screen");
    CHECK(!measure(31.25, 3, 0, 0, 0, &p), "a swing under 8 counts is noise");
    struct sf f;  // a flat line
    sf_init(&f, 10, -10);
    for (int c = 0; c < 300; c++) sf_push(&f, 0);
    CHECK(!sf_period(&f, SF_MIN_COLS, &p), "flat: no crossing");
    sf_init(&f, 10, -10);  // a single rising edge
    for (int c = 0; c < 300; c++) sf_push(&f, c < 100 ? -10 : 10);
    CHECK(!sf_period(&f, SF_MIN_COLS, &p), "one edge is no period");
}

// Pairs at 200 ns/div (2 samples a column): each column's max and min, fed as their mean
static bool measure_pairs(double period, float *p) {
    struct sf f;
    sf_init(&f, 20, -20);
    for (int c = 0; c < 300; c++) {
        double a = 20 * sin(6.283185307179586 * c / period), b = 20 * sin(6.283185307179586 * (c + 1) / period);
        sf_push(&f, (int)lrint((fmax(a, b) + fmin(a, b)) / 2));
    }
    return sf_period(&f, SF_MIN_COLS_PAIRS, p);
}

static void test_pairs(void) {
    float p;
    CHECK(measure_pairs(12.5, &p) && fabsf(p - 12.5f) < 0.3f, "10 MHz at 200 ns/div: %g columns", (double)p);
    CHECK(!measure_pairs(3.125, &p), "40 MHz at 200 ns/div is 3.1 columns: left to the counter");
    // 25-32 MHz at 200 ns/div (5 to 3.9 columns) is left to the counter too: a crossing count under about 4 columns
    // aliases (a 40 MHz sine, 3.1 columns, reads 4.2-5.1), so a lower limit would show 40 MHz as 25 MHz
    CHECK(!measure_pairs(5.0, &p) && !measure_pairs(4.1667, &p) && !measure_pairs(3.90625, &p), "no screen period under 8");
}

int main(void) {
    test_periods();
    test_rejected();
    test_pairs();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
