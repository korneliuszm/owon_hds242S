// fft.c against a direct DFT of the same windowed samples, a sine's bin power and refined frequency, the dB and sqrt helpers
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/fft.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static float tw[FFT_TABLE_LEN], work[FFT_WORK_LEN];

static double win(enum fft_window w, unsigned i, unsigned n) {
    double t = 2 * M_PI * i / n;
    return w == FFT_HANN ? 0.5 - 0.5 * cos(t) : w == FFT_BLACKMAN ? 0.42 - 0.5 * cos(t) + 0.08 * cos(2 * t) : 1.0;
}

static void sine(int8_t *x, unsigned n, double bin, double amp, double ph) {
    for (unsigned i = 0; i < n; i++) x[i] = (int8_t)lrint(amp * sin(2 * M_PI * bin * i / n + ph));
}

int main(void) {
    fft_table(tw);
    for (unsigned k = 0; k < FFT_TABLE_LEN; k += 97) CHECK(fabs(tw[k] - cos(2 * M_PI * k / FFT_MAX)) < 2e-7);

    static int8_t x[FFT_MAX];
    srand(1);
    for (unsigned n = 64; n <= FFT_MAX; n *= 2) {
        for (int w = 0; w < FFT_WINDOWS; w++) {
            for (unsigned i = 0; i < n; i++) x[i] = (int8_t)(rand() % 200 - 100);
            float s = fft_run(x, n, (enum fft_window)w, work, tw);
            double mean = 0, sw = 0, worst = 0, big = 0;
            for (unsigned i = 0; i < n; i++) mean += x[i], sw += win((enum fft_window)w, i, n);
            mean /= n;
            CHECK(fabs(s - sw) < 1e-2 * n / 64);
            for (unsigned k = 0; k <= n / 2; k += (n > 512 ? 7 : 1)) {
                double re = 0, im = 0;
                for (unsigned i = 0; i < n; i++) {
                    double v = (x[i] - mean) * win((enum fft_window)w, i, n);
                    re += v * cos(2 * M_PI * k * i / n), im -= v * sin(2 * M_PI * k * i / n);
                }
                double a = (k == 0 || k == n / 2 ? 1.0 : 2.0) * sqrt(re * re + im * im) / sw;
                double p = a * a, got = fft_bin(work, k);
                if (fabs(got - p) > worst) worst = fabs(got - p);
                if (p > big) big = p;
            }
            if (worst > 1e-4 * big + 1e-6) printf("n %u w %d worst %g big %g\n", n, w, worst, big);
            CHECK(worst <= 1e-4 * big + 1e-6);
        }
    }

    // a sine of amplitude 100 counts on a bin centre: power 100^2 (to the 8-bit rounding), the others far below
    for (int w = 0; w < FFT_WINDOWS; w++) {
        sine(x, 4096, 300, 100, 0.3);
        fft_run(x, 4096, (enum fft_window)w, work, tw);
        CHECK(fabs(fft_db(fft_bin(work, 300)) - 40.0) < 0.1);
        CHECK(fft_bin(work, 100) < 1.0f);
    }
    // a sine between bins: refined to a tenth of a bin, level within a dB (Hann)
    sine(x, 2048, 200.37, 90, 1.0);
    fft_run(x, 2048, FFT_HANN, work, tw);
    unsigned pk = 1;
    for (unsigned k = 1; k < 1024; k++) if (fft_bin(work, k) > fft_bin(work, pk)) pk = k;
    float d, lv = fft_peak_refine(work, pk, &d);
    CHECK(pk == 200);
    CHECK(fabs(pk + d - 200.37) < 0.05);
    CHECK(fabs(lv - 20 * log10(90.0)) < 1.0);

    // DC is removed
    memset(x, 40, 1024);
    fft_run(x, 1024, FFT_HANN, work, tw);
    CHECK(fft_bin(work, 0) < 1e-6f && fft_bin(work, 1) < 1e-6f);

    CHECK(fft_run(x, 1000, FFT_HANN, work, tw) == 0 && fft_run(x, 8192, FFT_HANN, work, tw) == 0);
    for (double p = 1e-12; p < 1e9; p *= 3.7) CHECK(fabs(fft_db((float)p) - 10 * log10(p)) < 1e-3);
    CHECK(fft_db(0) == FFT_DB_FLOOR);
    for (double v = 1e-6; v < 1e6; v *= 5.3) CHECK(fabs(fft_sqrt((float)v) / sqrt(v) - 1) < 1e-5);
    CHECK(fft_sqrt(0) == 0);
    printf(fails ? "test_fft: %d failures\n" : "test_fft: ok\n", fails);
    return fails != 0;
}
