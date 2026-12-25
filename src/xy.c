#include "xy.h"

#include <string.h>

#include "fft.h"
#include "genwave.h"

#define TWO_PI 6.28318531f

static void dot(uint8_t *bits, int x, int y) {
    if (x < 0 || y < 0 || x >= (int)XY_W || y >= (int)XY_H) return;
    bits[(unsigned)y * XY_STRIDE + ((unsigned)x >> 3)] |= (uint8_t)(1U << ((unsigned)x & 7U));
}

void xy_line(uint8_t *bits, int x0, int y0, int x1, int y1) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        dot(bits, x0, y0);
        if (x0 == x1 && y0 == y1) return;
        int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
}

unsigned xy_runs(const uint8_t *bits) {
    unsigned runs = 0;
    for (unsigned y = 0; y < XY_H; y++) {
        unsigned last = 0;
        for (unsigned b = 0; b < XY_STRIDE; b++) {
            unsigned v = bits[y * XY_STRIDE + b];
            unsigned starts = v & ~((v << 1) | last);  // a lit bit after a dark one, bit 0 leftmost
            last = v >> 7;
            for (; starts; starts &= starts - 1U) runs++;
        }
    }
    return runs;
}

unsigned xy_draw(uint8_t *bits, const int8_t *x, const int8_t *y, unsigned n) {
    const int cx = (int)XY_W / 2, cy = (int)XY_H / 2;
    memset(bits, 0, XY_BYTES);
    for (unsigned i = 0; i < n; i++) {
        unsigned from = i ? i - 1U : 0;
        xy_line(bits, cx + x[from], cy - y[from], cx + x[i], cy - y[i]);
    }
    unsigned runs = xy_runs(bits);
    for (unsigned step = 1; runs > XY_MAX_RUNS && step < n; step *= 4U) {
        memset(bits, 0, XY_BYTES);
        for (unsigned i = 0; i < n; i += step) dot(bits, cx + x[i], cy - y[i]);
        runs = xy_runs(bits);
    }
    return runs;
}

void xy_fold(struct xy_fold *f, const int8_t *ch1, const int8_t *ch2, unsigned count, float period) {
    memset(f, 0, sizeof *f);
    if (!(period >= 2.0f)) return;
    float step = 1.0f / period, at = 0;  // at: the phase, 0 .. 1
    for (unsigned i = 0; i < count; i++) {
        unsigned b = (unsigned)(at * (float)XY_PHASES) % XY_PHASES;
        if (f->n[b] < 0xFFFFU) {
            f->s1[b] += (float)ch1[i];
            f->s2[b] += (float)ch2[i];
            f->n[b]++;
        }
        at += step;
        if (at >= 1.0f) at -= 1.0f;
    }
}

bool xy_point(const struct xy_fold *f, unsigned bin, float kv1, float kv2, float r, float rin, float *v, float *i) {
    if (!f->n[bin]) return false;
    float v1 = f->s1[bin] / (float)f->n[bin] * kv1, v2 = f->s2[bin] / (float)f->n[bin] * kv2;
    *v = v2;
    *i = (v1 - v2) / r - v2 / rin;
    return true;
}

bool xy_curve(const struct xy_fold *f, unsigned bin, float kv1, float kv2, float r, float rin, float *v, float *i) {
    if (!f->n[bin]) return false;
    float sv = 0, si = 0, n = 0;
    for (unsigned k = 0; k <= 2U * XY_SMOOTH; k++) {
        float pv, pi;
        if (!xy_point(f, (bin + XY_PHASES - XY_SMOOTH + k) % XY_PHASES, kv1, kv2, r, rin, &pv, &pi)) continue;
        sv += pv, si += pi, n += 1;
    }
    *v = sv / n, *i = si / n;
    return true;
}

static float fabs_(float x) { return x < 0 ? -x : x; }

void xy_analyze(const struct xy_fold *f, float kv1, float kv2, float r, float rin, float hz, struct xy_result *res) {
    memset(res, 0, sizeof *res);
    // sums over the period against cos and sin: the generator's side, the part's voltage and its current
    float n = 0, i0 = 0, g0 = 0, ii = 0, va = 0, vb = 0, ia = 0, ib = 0, ga = 0, gb = 0;
    for (unsigned b = 0; b < XY_PHASES; b++) {
        float v, i;
        if (!xy_point(f, b, kv1, kv2, r, rin, &v, &i)) continue;
        float g = f->s1[b] / (float)f->n[b] * kv1;
        float t = (float)b / (float)XY_PHASES;
        float s = genwave_sin_turns(t), c = genwave_sin_turns(t < 0.75f ? t + 0.25f : t - 0.75f);
        n += 1, i0 += i, g0 += g, ii += i * i;
        va += v * c, vb += v * s, ia += i * c, ib += i * s, ga += g * c, gb += g * s;
        if (fabs_(v) > res->v_max) res->v_max = fabs_(v);
        if (fabs_(i) > res->i_max) res->i_max = fabs_(i);
        if (i > res->i_pos) res->i_pos = i, res->vf_pos = v;
        if (i < -res->i_neg) res->i_neg = -i, res->vf_neg = v;
    }
    if (n < (float)(XY_PHASES / 4U)) return;  // too few points of the period to say anything
    // the fundamentals, as amplitudes (the DC part drops out of a whole period)
    float k = 2.0f / n;
    va *= k, vb *= k, ia *= k, ib *= k, ga *= k, gb *= k;
    float vv = va * va + vb * vb, cur = ia * ia + ib * ib, gg = ga * ga + gb * gb;
    if (gg < 100.0f * kv1 * kv1) return;  // no drive on the first channel: Gen Out not connected there
    // "open": the largest current next to a short's and one channel's resolution as a current
    float imax = fft_sqrt(gg) / r;
    if (res->i_max < 0.02f * imax + 0.7f * fabs_(kv1) / r) {
        res->part = XY_PART_OPEN;
        return;
    }
    // of the current's power about its mean, what the fundamental doesn't hold
    float total = ii - i0 * i0 / n, rest = total - cur * n / 2.0f;
    // and more than one channel's step: under it the two channels' rounding looks like harmonics
    if (rest > 0.03f * total && rest > n * kv1 / r * (kv1 / r)) {  // more than 17 % of the current is harmonics
        res->part = XY_PART_DIODE;
        float least = 0.08f * imax;
        if (res->i_pos < least) res->i_pos = 0, res->vf_pos = 0;
        if (res->i_neg < least) res->i_neg = 0, res->vf_neg = 0;
        return;
    }
    if (vv < 0.0004f * gg) {
        res->part = XY_PART_SHORT;
        return;
    }
    if (!(cur > 0)) return;
    // Z = V / I of the fundamentals
    float re = (va * ia + vb * ib) / cur, x = (va * ib - vb * ia) / cur;
    res->r = re > 0 ? re : 0;
    float tilt = fabs_(x), low = 0.364f * re, high = 2.75f * re;  // 20 and 70 degrees
    if (tilt <= low) {
        res->r = fft_sqrt(re * re + x * x);
        res->part = XY_PART_R;
    } else if (x < 0) {
        res->c = 1.0f / (TWO_PI * hz * tilt);
        res->part = tilt > high ? XY_PART_C : XY_PART_RC;
    } else {
        res->l = x / (TWO_PI * hz);
        res->part = tilt > high ? XY_PART_L : XY_PART_RL;
    }
}
