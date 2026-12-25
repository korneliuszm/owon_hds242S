// xy.c: the picture's runs and clipping, and parts told apart from the two records a series resistor gives
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "xy.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define N 4000U
#define PERIOD 500.0
#define KV 0.04f  // volts a count at 1 V/div, probe 1x
#define RIN 1e6
static uint8_t bits[XY_BYTES];
static int8_t c1[N], c2[N];
static struct xy_fold fold;

static int8_t count(double v) {
    long k = lround(v / KV);
    return (int8_t)(k > 127 ? 127 : k < -127 ? -127 : k);
}

static int lit(int x, int y) { return bits[(unsigned)y * XY_STRIDE + (unsigned)x / 8U] >> (x & 7) & 1; }

static void picture(void) {
    memset(bits, 0, sizeof bits);
    xy_line(bits, -50, 10, 400, 10);  // clipped to the row
    assert(lit(0, 10) && lit(299, 10) && xy_runs(bits) == 1);
    xy_line(bits, 7, 0, 7, 199);
    assert(xy_runs(bits) == 1 + 199);  // row 10's run holds column 7 already
    xy_line(bits, 8, 3, 8, 3);         // next to it: the same run
    assert(xy_runs(bits) == 200);
    for (unsigned i = 0; i < N; i++) c1[i] = (int8_t)lround(100 * sin(i / 40.0)), c2[i] = (int8_t)lround(80 * cos(i / 40.0));
    assert(xy_draw(bits, c1, c2, N) < XY_MAX_RUNS);
    assert(lit(150 + 100, 100) || lit(150 + 100, 99) || lit(150 + 100, 101));
    unsigned seed = 1;
    for (unsigned i = 0; i < N; i++) {  // noise: too many runs as lines, then as points
        seed = seed * 1103515245U + 12345U;
        c1[i] = (int8_t)(seed >> 16), c2[i] = (int8_t)(seed >> 24);
    }
    assert(xy_draw(bits, c1, c2, N) <= XY_MAX_RUNS);
}

// The part's current from the voltage across it, solved for a Thevenin source (vg, rs)
typedef double (*part_fn)(double v);
static double diode_v;
static double diode(double v) { return 1e-12 * (exp(v / (2 * 0.02585)) - 1) + 0 * diode_v; }
static double zeners(double v) { return v > 1.2 ? (v - 1.2) / 20 : v < -1.2 ? (v + 1.2) / 20 : 0; }

static struct xy_result nonlinear(part_fn fn, double r) {
    for (unsigned i = 0; i < N; i++) {
        double vg = 2.45 * sin(2 * M_PI * i / PERIOD), lo = -2.5, hi = 2.5;
        for (int k = 0; k < 60; k++) {  // vg = v + r (i_part(v) + v / RIN)
            double v = (lo + hi) / 2;
            if (v + r * (fn(v) + v / RIN) > vg) hi = v;
            else lo = v;
        }
        c1[i] = count(vg), c2[i] = count(lo);
    }
    xy_fold(&fold, c1, c2, N, (float)PERIOD);
    struct xy_result res;
    xy_analyze(&fold, KV, KV, (float)r, (float)RIN, 500, &res);
    return res;
}

// A linear part of impedance (zr, zx) at the test frequency
static struct xy_result linear(double r, double zr, double zx) {
    double yr = zr / (zr * zr + zx * zx) + 1 / RIN, yx = -zx / (zr * zr + zx * zx);  // with the input in parallel
    double dr = 1 + r * yr, dx = r * yx, d2 = dr * dr + dx * dx;                     // v2 = vg / (1 + r y)
    for (unsigned i = 0; i < N; i++) {
        double w = 2 * M_PI * i / PERIOD, vg = 2.45 * sin(w);
        c1[i] = count(vg), c2[i] = count(2.45 * (dr * sin(w) - dx * cos(w)) / d2);
    }
    xy_fold(&fold, c1, c2, N, (float)PERIOD);
    struct xy_result res;
    xy_analyze(&fold, KV, KV, (float)r, (float)RIN, 500, &res);
    return res;
}

static int near(double a, double want, double rel) { return fabs(a - want) <= want * rel; }

// The sum of the current's second differences round the period: how ragged the curve is
static double ragged(int smooth) {
    double sum = 0;
    for (unsigned b = 0; b < XY_PHASES; b++) {
        float v, i[3];
        for (unsigned k = 0; k < 3; k++) {
            unsigned at = (b + k) % XY_PHASES;
            assert(smooth ? xy_curve(&fold, at, KV, KV, 2000, (float)RIN, &v, &i[k])
                          : xy_point(&fold, at, KV, KV, 2000, (float)RIN, &v, &i[k]));
        }
        sum += fabs((double)i[0] - 2 * (double)i[1] + (double)i[2]);
    }
    return sum;
}

int main(void) {
    picture();
    struct xy_result s = linear(1000, 1000, 0);
    assert(s.part == XY_PART_R && near(s.r, 1000, 0.05));
    s = linear(1000, 4700, 0);
    assert(s.part == XY_PART_R && near(s.r, 4700, 0.08));
    double xc = 1 / (2 * M_PI * 500 * 330e-9);
    s = linear(1000, 0.001, -xc);
    assert(s.part == XY_PART_C && near(s.c, 330e-9, 0.08));
    s = linear(1000, 0.001, 2 * M_PI * 500 * 0.3);
    assert(s.part == XY_PART_L && near(s.l, 0.3, 0.1));
    // 47 nF behind 2k at 50 Hz: the drop on the resistor is two counts, and their rounding is no diode
    for (int k = 0; k < 20; k++) {
        double z = 67700.0 * (1 + 0.01 * k);
        s = linear(2000, 0.001, -z);
        assert(s.part == XY_PART_C && near(s.c, 1 / (2 * M_PI * 500 * z), 0.25));
    }
    linear(2000, 0.001, -6770);  // 47 nF at 500 Hz
    printf("ragged %g smoothed %g\n", ragged(0), ragged(1));
    assert(ragged(1) < ragged(0) / 3);
    s = linear(1000, 1000, -1000);
    assert(s.part == XY_PART_RC && near(s.r, 1000, 0.1));
    s = linear(1000, 1e9, 0);
    assert(s.part == XY_PART_OPEN);
    s = linear(100000, 1e9, 0);
    assert(s.part == XY_PART_OPEN);
    s = linear(1000, 0.1, 0);
    assert(s.part == XY_PART_SHORT);
    s = nonlinear(diode, 1000);
    assert(s.part == XY_PART_DIODE && s.vf_pos > 0.8 && s.vf_pos < 1.2 && s.vf_neg == 0 && s.i_neg == 0);
    s = nonlinear(zeners, 1000);
    assert(s.part == XY_PART_DIODE && s.vf_pos > 1.1 && s.vf_pos < 1.4 && s.vf_neg < -1.1 && s.vf_neg > -1.4);
    memset(c1, 0, sizeof c1), memset(c2, 0, sizeof c2);  // nothing connected
    xy_fold(&fold, c1, c2, N, (float)PERIOD);
    xy_analyze(&fold, KV, KV, 1000, (float)RIN, 500, &s);
    assert(s.part == XY_PART_NONE);
    printf("xy ok\n");
    return 0;
}
