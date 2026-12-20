// Windowed real FFT: an N/2-point complex FFT of the sample pairs, then the split into the real transform's bins.
// One quarter-wave cosine table serves the twiddles, the windows and the split; no libm (the firmware has none).
#include "fft.h"

#include <string.h>

#include "genwave.h"

void fft_table(float *tw) {
    for (unsigned k = 0; k < FFT_TABLE_LEN; k++) tw[k] = genwave_sin_turns((float)k / (float)FFT_MAX + 0.25f);
}

// cos(2 pi j / FFT_MAX) for any j (taken modulo FFT_MAX)
static float cos_t(const float *tw, unsigned j) {
    j &= FFT_MAX - 1U;
    if (j <= FFT_MAX / 4U) return tw[j];
    if (j <= FFT_MAX / 2U) return -tw[FFT_MAX / 2U - j];
    if (j <= 3U * FFT_MAX / 4U) return -tw[j - FFT_MAX / 2U];
    return tw[FFT_MAX - j];
}
static float sin_t(const float *tw, unsigned j) { return cos_t(tw, j + 3U * FFT_MAX / 4U); }  // cos(x - pi/2)

static unsigned rev_bits(unsigned v, unsigned bits) {
    unsigned r = 0;
    for (unsigned i = 0; i < bits; i++, v >>= 1) r = (r << 1) | (v & 1U);
    return r;
}

// In place, m complex values interleaved (re, im), a power of two
static void complex_fft(float *z, unsigned m, const float *tw) {
    unsigned bits = 0;
    while ((1U << bits) < m) bits++;
    for (unsigned i = 0; i < m; i++) {
        unsigned j = rev_bits(i, bits);
        if (j > i) {
            float a = z[2U * i], b = z[2U * i + 1U];
            z[2U * i] = z[2U * j], z[2U * i + 1U] = z[2U * j + 1U];
            z[2U * j] = a, z[2U * j + 1U] = b;
        }
    }
    for (unsigned len = 2; len <= m; len <<= 1) {
        unsigned half = len / 2U, step = FFT_MAX / len;
        for (unsigned k = 0; k < half; k++) {
            float wr = cos_t(tw, k * step), wi = -sin_t(tw, k * step);
            for (unsigned i = k; i < m; i += len) {
                float *a = &z[2U * i], *b = &z[2U * (i + half)];
                float tr = b[0] * wr - b[1] * wi, ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr, b[1] = a[1] - ti;
                a[0] += tr, a[1] += ti;
            }
        }
    }
}

static float win_coef(enum fft_window w, const float *tw, unsigned j) {  // j: the angle in table steps
    switch (w) {
    case FFT_HANN: return 0.5f - 0.5f * cos_t(tw, j);
    case FFT_BLACKMAN: return 0.42f - 0.5f * cos_t(tw, j) + 0.08f * cos_t(tw, 2U * j);
    default: return 1.0f;
    }
}

// |X[k]|^2 scaled to a sine's amplitude squared, from Z[k] = (zr, zi) and Z[m-k] = (or_, oi); J: k in table steps
static float split_power(float zr, float zi, float or_, float oi, const float *tw, unsigned j, float norm) {
    float er = 0.5f * (zr + or_), ei = 0.5f * (zi - oi);  // Xe = (Z[k] + conj Z[m-k]) / 2
    float dr = 0.5f * (zr - or_), di = 0.5f * (zi + oi);  // (Z[k] - conj Z[m-k]) / 2
    float our = di, oui = -dr;                            // Xo = that / i
    float wr = cos_t(tw, j), wi = -sin_t(tw, j);
    float re = er + our * wr - oui * wi, im = ei + our * wi + oui * wr;
    return (re * re + im * im) * 4.0f * norm * norm;
}

float fft_run(const int8_t *x, unsigned n, enum fft_window w, float *work, const float *tw) {
    if (n < 64U || n > FFT_MAX || (n & (n - 1U)) || w >= FFT_WINDOWS) return 0;
    int32_t sum = 0;
    for (unsigned i = 0; i < n; i++) sum += x[i];
    float mean = (float)sum / (float)n, wsum = 0;
    unsigned step = FFT_MAX / n, m = n / 2U;
    for (unsigned i = 0; i < n; i++) {
        float c = win_coef(w, tw, i * step);
        wsum += c;
        work[i] = ((float)x[i] - mean) * c;  // pairs (even, odd) are the complex input's re and im
    }
    complex_fft(work, m, tw);
    float norm = 1.0f / wsum;
    float z0r = work[0], z0i = work[1];
    // The split: X[k] = Xe + W^k Xo, Xe = (Z[k] + conj Z[m-k]) / 2, Xo = (Z[k] - conj Z[m-k]) / 2i, W = e^(-2 pi i k / n).
    // Bin k and bin m-k are computed from the same two values, then written over their real parts (power at work[2k]).
    for (unsigned k = 1; k <= m / 2U; k++) {
        unsigned q = m - k;
        float ar = work[2U * k], ai = work[2U * k + 1U], br = work[2U * q], bi = work[2U * q + 1U];
        float pk = split_power(ar, ai, br, bi, tw, k * step, norm);
        float pq = k == q ? pk : split_power(br, bi, ar, ai, tw, q * step, norm);
        work[2U * k] = pk;
        work[2U * q] = pq;
    }
    float p0 = (z0r + z0i) * norm, pm = (z0r - z0i) * norm;  // bin 0 and the last bin are real and count once
    work[0] = p0 * p0;
    work[2U * m] = pm * pm;
    return wsum;
}

// ln m by 2 atanh((m - 1) / (m + 1)), m in [1, 2): z <= 1/3, series to z^7 (error about 1e-5 in ln)
float fft_db(float p) {
    if (!(p > 1e-20f)) return FFT_DB_FLOOR;
    uint32_t b;
    memcpy(&b, &p, sizeof b);
    int e = (int)(b >> 23) - 127;
    b = (b & 0x007FFFFFU) | 0x3F800000U;
    float m;
    memcpy(&m, &b, sizeof m);
    float z = (m - 1.0f) / (m + 1.0f), z2 = z * z;
    float ln_m = 2.0f * z * (1.0f + z2 * (1.0f / 3.0f + z2 * (0.2f + z2 * (1.0f / 7.0f + z2 * (1.0f / 9.0f)))));
    return 3.01029996f * (float)e + 4.34294482f * ln_m;
}

float fft_sqrt(float x) {
    if (!(x > 0.0f)) return 0.0f;
    uint32_t b;
    memcpy(&b, &x, sizeof b);
    b = (b >> 1) + 0x1FBD1DF5U;  // a first guess within 4 %
    float r;
    memcpy(&r, &b, sizeof r);
    for (int i = 0; i < 3; i++) r = 0.5f * (r + x / r);
    return r;
}

float fft_peak_refine(const float *work, unsigned k, float *delta) {
    float a = fft_db(fft_bin(work, k - 1U)), b = fft_db(fft_bin(work, k)), c = fft_db(fft_bin(work, k + 1U));
    float den = a - 2.0f * b + c, d = 0;
    if (den < -1e-6f) d = 0.5f * (a - c) / den;
    if (d > 0.5f) d = 0.5f;
    if (d < -0.5f) d = -0.5f;
    *delta = d;
    return b - 0.25f * (a - c) * d;
}
