// V/div between the steps (vdiv.c): the steps, the range a fine one is measured at, the nearest step, rounding, the
// arrows' grid, names at the probe tip, and the 12-bit code of the settings and references over every value it has.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vdiv.h"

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

static const uint32_t steps[VDIV_STEPS] = {10000, 20000, 50000, 100000, 200000, 500000, 1000000, 2000000, 5000000, 10000000};

static void test_steps(void) {
    for (unsigned r = 0; r < VDIV_STEPS; r++) {
        uint32_t uv = steps[r];
        CHECK(vdiv_step_uv(r) == uv && vdiv_range(uv) == r && vdiv_nearest(uv) == r && vdiv_round(uv) == uv, "step %u", r);
        CHECK(vdiv_code(true, uv) == VDIV_CODE_STEP && vdiv_code(false, uv) == 0, "step %u's code", r);
    }
    CHECK(vdiv_of_code(0) == 0 && vdiv_of_code(VDIV_CODE_STEP) == 0 && vdiv_of_code(2701) == 0, "codes without a value");
}

// Every value of three digits: 10.0 mV to 9.99 V
static void test_every(void) {
    uint32_t last = 0;
    for (unsigned code = 1; code <= 2700; code++) {
        uint32_t uv = vdiv_of_code(code);
        unsigned r = vdiv_range(uv), n = vdiv_nearest(uv);
        CHECK(uv > last && uv >= VDIV_UV_MIN && uv < VDIV_UV_MAX && vdiv_round(uv) == uv, "code %u: %u uV", code, (unsigned)uv);
        last = uv;
        if (uv != steps[r]) CHECK(vdiv_code(true, uv) == code, "%u uV's code %u", (unsigned)uv, vdiv_code(true, uv));
        // Never a finer range, which would clip on the screen; magnified under 2.5 times
        CHECK(steps[r] >= uv && (r == 0 || steps[r - 1] < uv) && (double)steps[r] / uv < 2.5, "%u uV: range %u", (unsigned)uv, r);
        for (unsigned k = 0; k < VDIV_STEPS; k++)
            CHECK(fabs(log((double)uv / steps[n])) <= fabs(log((double)uv / steps[k])) + 1e-12, "%u uV: nearest %u, not %u", (unsigned)uv, n, k);
        static const uint16_t probes[] = {1, 10, 100, 1000};
        for (unsigned p = 0; p < 4; p++) {
            const char *s = vdiv_name((uint64_t)uv * probes[p]);
            char *end;
            double v = strtod(s, &end) * (!strcmp(end, "mV") ? 1e-3 : !strcmp(end, "kV") ? 1e3 : 1);
            CHECK(fabs(v / (uv * 1e-6 * probes[p]) - 1) < 1e-9 && strlen(s) <= 6 && (*end == 'm' || *end == 'k' || !strcmp(end, "V")),
                  "%u uV at %uX: %s", (unsigned)uv, probes[p], s);
        }
    }
}

static void test_cases(void) {
    static const struct {
        uint64_t uv;
        const char *name;
    } names[] = {{2350000, "2.35V"}, {2300000, "2.3V"}, {3000000, "3V"}, {101000, "101mV"}, {10100, "10.1mV"},
                 {99900, "99.9mV"}, {21000000, "21V"}, {1200000000, "1.2kV"}, {9990000000ULL, "9.99kV"}, {10000000000ULL, "10kV"}};
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
        CHECK(!strcmp(vdiv_name(names[i].uv), names[i].name), "%s: %s", names[i].name, vdiv_name(names[i].uv));
    static const struct {
        uint32_t in, uv;
    } r[] = {{2347000, 2350000}, {2344999, 2340000}, {99960, 100000}, {999600, 1000000}, {12340, 12300}, {1, 10000},
             {0, 10000}, {9999999, 10000000}, {UINT32_MAX, 10000000}};
    for (unsigned i = 0; i < sizeof r / sizeof r[0]; i++)
        CHECK(vdiv_round(r[i].in) == r[i].uv, "%u rounds to %u", (unsigned)r[i].in, (unsigned)vdiv_round(r[i].in));
    static const struct {
        uint32_t uv;
        bool up;
        uint32_t to;
    } s[] = {{1000000, true, 1100000}, {1000000, false, 990000}, {2350000, true, 2400000}, {2350000, false, 2300000},
             {9900000, true, 10000000}, {10000000, true, 10000000}, {10000000, false, 9900000}, {10000, false, 10000},
             {10000, true, 11000}, {99000, true, 100000}, {100000, false, 99000}, {990000, true, 1000000}, {10100, false, 10000}};
    for (unsigned i = 0; i < sizeof s / sizeof s[0]; i++)
        CHECK(vdiv_fine_step(s[i].uv, s[i].up) == s[i].to, "%u %s: %u", (unsigned)s[i].uv, s[i].up ? "up" : "down",
              (unsigned)vdiv_fine_step(s[i].uv, s[i].up));
    unsigned n = 0;  // 90 steps a decade, the 1-2-5 ones among them, and the same way back
    for (uint32_t uv = VDIV_UV_MIN; uv != VDIV_UV_MAX && n < 1000; n++) {
        uint32_t next = vdiv_fine_step(uv, true);
        CHECK(vdiv_fine_step(next, false) == uv && vdiv_round(next) == next, "from %u", (unsigned)uv);
        uv = next;
    }
    CHECK(n == 270, "%u steps from 10 mV to 10 V", n);
}

int main(void) {
    test_steps();
    test_every();
    test_cases();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
