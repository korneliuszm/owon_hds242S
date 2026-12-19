// genwave.c: its maths against libm and known Bessel values, each shape's range against 8192 points (the table's)
#include <math.h>
#include <stdio.h>

#include "genwave.h"

#define D(x) ((double)(x))
#define TWO_PI 6.283185307179586

static int fails, checks;
#define CHECK(c, ...)                      \
    do {                                   \
        checks++;                          \
        if (!(c)) {                        \
            printf("FAIL %d: ", __LINE__); \
            printf(__VA_ARGS__);           \
            printf("\n");                  \
            fails++;                       \
        }                                  \
    } while (0)

static void test_maths(void) {
    double es = 0, ee = 0, el = 0;
    for (int i = -4000; i <= 4000; i++) {
        double t = i / 1000.0, x = i / 100.0;
        double ds = fabs(D(genwave_sin_turns((float)t)) - sin(TWO_PI * t));
        double de = fabs(D(genwave_exp((float)(x / 2))) - exp(x / 2)) / exp(x / 2);
        if (ds > es) es = ds;
        if (de > ee) ee = de;
        if (i > 0) {
            double dl = fabs(D(genwave_ln((float)x)) - log(x));
            if (dl > el) el = dl;
        }
    }
    CHECK(es < 2e-6, "sin error %g", es);
    CHECK(ee < 5e-6, "exp relative error %g", ee);  // a 14-bit step is 6e-5
    CHECK(el < 2e-6, "ln error %g", el);
    CHECK(genwave_exp(-100) == 0, "exp underflow");
    static const struct { float x; double j0, y0; } b[] = {
        {0.2f, 0.990024972, -1.081105322}, {1, 0.765197687, 0.088256964}, {2.5f, -0.048383776, 0.498070359},
        {3, -0.260051955, 0.376850010},    {5, -0.177596771, -0.308517626}, {10, -0.245935765, 0.055671167},
        {30, -0.086367983, -0.117295115},
    };
    for (unsigned i = 0; i < sizeof b / sizeof b[0]; i++) {
        double j = D(genwave_j0(b[i].x)), y = D(genwave_y0(b[i].x));
        CHECK(fabs(j - b[i].j0) < 2e-6, "J0(%g) %.7f, %.7f", D(b[i].x), j, b[i].j0);
        CHECK(fabs(y - b[i].y0) < 2e-6, "Y0(%g) %.7f, %.7f", D(b[i].x), y, b[i].y0);
    }
}

// Every shape spans 0..1 on the table's points: its range neither cut (over 1e-4 of the span) nor short (0.2 %)
static void test_ranges(void) {
    for (int w = 0; w < GENWAVE_COUNT; w++) {
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < 8192; i++) {
            float v = genwave_raw(w, i / 8192.0f);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        float a = genwave_range[w][0], z = genwave_range[w][1], span = z - a;
        CHECK(lo >= a - 1e-4f * span && hi <= z + 1e-4f * span && lo <= a + 2e-3f * span && hi >= z - 2e-3f * span,
              "%s: points %.8f..%.8f, range %.8f..%.8f", genwave_names[w], D(lo), D(hi), D(a), D(z));
        CHECK(genwave_value(w, 0) >= 0 && genwave_value(w, 0.999f) <= 1, "%s scaled", genwave_names[w]);
    }
    CHECK(genwave_value(GENWAVE_STAIR_UP, 0) == 0 && genwave_value(GENWAVE_STAIR_UP, 0.99f) == 1, "stairs end to end");
    CHECK(genwave_value(GENWAVE_COUNT, 0.3f) == 0.5f && genwave_value(-1, 0.3f) == 0.5f, "unknown shape");
    CHECK(genwave_names[GENWAVE_COUNT] == 0, "names end");
}

int main(void) {
    test_maths();
    test_ranges();
    printf("genwave: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
