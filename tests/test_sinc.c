// sinc.c: the curve through a record's points, against the sine it samples, and what the gateware's arithmetic promises
// (test_gw_curve compares it with the gateware itself)
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "sinc.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// The worst error of a sine of amplitude 100 counts at f periods a sample, in counts, over phases and places
static double worst(double f) {
    double w = 0;
    for (int ph = 0; ph < 40; ph++)
        for (unsigned s = 0; s < SINC_STEPS; s++) {
            int16_t p[SINC_POINTS];
            for (int i = 0; i < (int)SINC_POINTS; i++)
                p[i] = (int16_t)lround(25600 * sin(2 * M_PI * (f * (i - SINC_BEFORE) + ph / 40.0)));
            w = fmax(w, fabs(sinc_value(p, s) - 25600 * sin(2 * M_PI * (f * s / SINC_STEPS + ph / 40.0))) / 256);
        }
    return w;
}

int main(void) {
    int16_t p[SINC_POINTS], q[SINC_POINTS];
    for (int v = -32768; v <= 32767; v += 257) {  // a flat record stays flat, to the 16 bits' ends
        for (unsigned i = 0; i < SINC_POINTS; i++) p[i] = (int16_t)v;
        bool flat = true;
        for (unsigned s = 0; s < SINC_STEPS; s++) flat = flat && sinc_value(p, s) == v;
        CHECK(flat);
    }
    unsigned r = 1;
    for (int k = 0; k < 500; k++) {
        for (unsigned i = 0; i < SINC_POINTS; i++) p[i] = (int16_t)((r = r * 1103515245U + 12345U) >> 16);
        for (unsigned i = 0; i < SINC_POINTS; i++) q[i] = p[SINC_POINTS - 1 - i];
        CHECK(sinc_value(p, 0) == p[SINC_BEFORE]);  // through the samples
        bool same = true;
        for (unsigned s = 1; s < SINC_STEPS; s++)  // the middle's own weights are 2/512 off that, for their sum
            same = same && (s == SINC_STEPS / 2 || sinc_value(p, s) == sinc_value(q, SINC_STEPS - s));
        CHECK(same);  // turned round, the same curve
    }
    for (unsigned s = 1; s < SINC_STEPS; s++) {  // past the 16 bits (every point pulling one way): cut, not wrapped
        for (unsigned i = 0; i < SINC_POINTS; i++) {
            memset(q, 0, sizeof q);
            q[i] = 32767;
            p[i] = sinc_value(q, s) < 0 ? -32768 : 32767;
        }
        for (unsigned i = 0; i < SINC_POINTS; i++) q[i] = p[i] < 0 ? 32767 : -32768;
        CHECK(sinc_value(p, s) == 32767 && sinc_value(q, s) == -32768);
    }

    static const struct {
        double f, most;  // periods a sample; counts of 100
    } sines[] = {{0.04, 1}, {0.16, 1}, {0.28, 2}, {0.4, 3}};  // 10, 40, 70 and 100 MHz at 250 MS/s
    for (unsigned k = 0; k < 4; k++) {
        double w = worst(sines[k].f);
        printf("%.2f periods a sample: at most %.2f counts of 100 off\n", sines[k].f, w);
        CHECK(w < sines[k].most);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
