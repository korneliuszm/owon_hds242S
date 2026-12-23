// topbase.c on the screen's 600 points: (max, min) of 300 columns, each spanning its samples and the trace at both edges, as
// the gateware gives them. The forms with two levels read top minus base whatever rides on them; the others max - min.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "topbase.h"

static int failures, checks;

enum form { SQUARE, SINE, TRIANGLE, DC };

struct sig {
    enum form form;
    double amp, duty, overshoot, noise;  // half the swing (counts); high fraction; of the swing; sigma (counts)
};

static double uniform(void) { return (rand() + 0.5) / ((double)RAND_MAX + 1); }
static double gauss(double s) { return s > 0 ? s * sqrt(-2 * log(uniform())) * cos(2 * M_PI * uniform()) : 0; }

// t in periods
static double at(const struct sig *s, double t) {
    double p = t - floor(t);
    switch (s->form) {
    case SQUARE: {
        double since = p < s->duty ? p : p - s->duty, v = p < s->duty ? s->amp : -s->amp;  // rings after each edge
        double ring = 2 * s->amp * s->overshoot * exp(-since * 60) * cos(since * 2 * M_PI * 25);
        return v + (p < s->duty ? ring : -ring);
    }
    case SINE: return s->amp * sin(2 * M_PI * p);
    case TRIANGLE: return s->amp * (p < 0.5 ? 4 * p - 1 : 3 - 4 * p);
    default: return 0;
    }
}

struct out {
    struct topbase t;
    int max, min;
};

static struct out run(const struct sig *s, double periods, double per_col, double offset) {
    uint16_t h[256] = {0};
    struct out o = {.max = -128, .min = 127};
    double phase = uniform();
    int prev = 0;
    unsigned n = (unsigned)(300 * per_col);
    for (unsigned c = 0, k = 0; c < 300; c++) {
        int hi = -128, lo = 127;
        if (c) hi = lo = prev;
        for (; k < (unsigned)((c + 1) * per_col) && k < n; k++) {
            double v = offset + at(s, phase + periods * k / n) + gauss(s->noise);
            v = v > 127 ? 127 : v < -128 ? -128 : v;
            prev = (int)lround(v);
            hi = prev > hi ? prev : hi, lo = prev < lo ? prev : lo;
        }
        h[hi + 128]++, h[lo + 128]++;
        o.max = hi > o.max ? hi : o.max, o.min = lo < o.min ? lo : o.min;
    }
    topbase(h, &o.t);
    return o;
}

// Every amplitude, number of periods, samples a column: the worst distance of top and base from TRUTH (levels) or the
// extremes (none), within TOL counts and REL of the swing
static void form(const char *name, struct sig s, bool levels, double offset, double tol, double rel) {
    static const double amps[] = {18, 22, 30, 62, 90}, periods[] = {1.3, 2, 5.4, 11, 23.7}, per[] = {2, 10, 50};
    double worst = 0;
    unsigned bad = 0, cases = 0, clear = 0;
    for (unsigned a = 0; a < 5; a++)
        for (unsigned p = 0; p < 5; p++)
            for (unsigned q = 0; q < 3; q++)
                for (int r = 0; r < 10; r++) {
                    struct sig x = s;
                    x.amp = amps[a];
                    if (x.duty != 0 && fmin(x.duty, 1 - x.duty) * 300 / periods[p] < 2) continue;  // under 2 columns
                    struct out o = run(&x, periods[p], per[q], offset);
                    double top = levels ? fmin(offset + x.amp, 127) : o.max, base = levels ? fmax(offset - x.amp, -128) : o.min;
                    double err = fmax(fabs((double)o.t.top - top), fabs((double)o.t.base - base));
                    worst = fmax(worst, err);
                    bad += err > tol + rel * x.amp;
                    clear += o.t.clear_top + o.t.clear_base;
                    cases++;
                }
    printf("%-38s %5u cases, %3.0f %% clear, worst %5.2f counts, %u wrong\n", name, cases, cases ? 50.0 * clear / cases : 0, worst, bad);
    checks++;
    failures += bad != 0 || !cases;
}

// About one period a column and more: the peaks of the columns gather at the extremes, read within a cluster's width
static void dense(const char *name, enum form f) {
    double worst = 0;
    for (int amp = 20; amp <= 120; amp += 20)
        for (double p = 80; p < 2000; p *= 1.13) {
            struct out o = run(&(struct sig){.form = f, .amp = amp, .duty = 0.5}, p, 50, 0);
            worst = fmax(worst, fmax((double)((float)o.max - o.t.top), (double)(o.t.base - (float)o.min)) / (2 * amp));
        }
    printf("%s, 0.27 to 6 periods a column: at most %.1f %% of the swing inside the extremes\n", name, 100 * worst);
    checks++;
    failures += worst > 0.05;
}

// DC and noise: the swing. The columns' maxima gather at about +2 sigma, their minima at -2: one screen in 100 may look clear
static void flat(double noise, double level) {
    unsigned bad = 0;
    for (int r = 0; r < 300; r++) {
        struct out o = run(&(struct sig){.form = DC, .noise = noise}, 1, 10, level);
        bad += o.t.clear_top || o.t.clear_base || o.t.top != (float)o.max || o.t.base != (float)o.min;
    }
    printf("DC at %g, noise %g counts: %u of 300 not the extremes\n", level, noise, bad);
    checks++;
    failures += bad > 3 || (noise < 4 && bad);
}

int main(int argc, char **argv) {
    srand(argc > 1 ? (unsigned)atoi(argv[1]) : 20261220U);
    form("square", (struct sig){.form = SQUARE, .duty = 0.5}, true, 0, 0.6, 0);
    form("square, noise 1 count", (struct sig){.form = SQUARE, .duty = 0.5, .noise = 1}, true, 0, 5, 0);
    form("square, 15 % overshoot", (struct sig){.form = SQUARE, .duty = 0.5, .overshoot = 0.15}, true, 0, 1, 0.04);
    form("square, 40 % overshoot", (struct sig){.form = SQUARE, .duty = 0.5, .overshoot = 0.4}, true, 0, 1, 0.04);
    form("pulse, 1 %", (struct sig){.form = SQUARE, .duty = 0.01}, true, 0, 0.6, 0);
    form("pulse, 99 %", (struct sig){.form = SQUARE, .duty = 0.99}, true, 0, 0.6, 0);
    form("pulse, 10 %, off centre", (struct sig){.form = SQUARE, .duty = 0.1}, true, 25, 0.6, 0);
    form("square, clipped", (struct sig){.form = SQUARE, .duty = 0.5}, true, 60, 0.6, 0);
    form("sine", (struct sig){.form = SINE}, false, 0, 0, 0);
    form("sine, noise", (struct sig){.form = SINE, .noise = 1.5}, false, 0, 0, 0);
    form("triangle", (struct sig){.form = TRIANGLE}, false, 0, 0, 0);
    dense("sine", SINE);
    dense("triangle", TRIANGLE);
    dense("square", SQUARE);
    static const double noise[] = {0, 1, 3, 4, 4.5, 5, 5.5, 6, 7, 8, 12, 20};
    for (unsigned k = 0; k < sizeof noise / sizeof noise[0]; k++) flat(noise[k], k % 2 ? 30 : 0);
    uint16_t h[256] = {0};
    struct topbase t;
    for (int k = 0; k < 4; k++) h[128 - 60 + 40 * k] = 150;  // four levels, two in each half: neither stands out
    topbase(h, &t);
    checks++;
    failures += t.top != 60 || t.base != -60 || t.clear_top || t.clear_base;
    memset(h, 0, sizeof h);
    topbase(h, &t);  // no values
    checks++;
    failures += t.top != 0 || t.base != 0 || t.clear_top || t.clear_base;
    h[255] = 65535, h[0] = 65535;  // both rails, the counts full
    topbase(h, &t);
    checks++;
    failures += t.top != 127 || t.base != -128 || !t.clear_top || !t.clear_base;
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
