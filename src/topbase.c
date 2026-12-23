#include "topbase.h"

// The level of the bins from..to: the fullest cluster of w bins either side of a centre a..b, its mean. Clear when it holds
// NEED twentieths of their values: a flat level does, a sine's peak, a ramp, noise or two levels don't.
static bool level(const uint16_t *h, int from, int to, int a, int b, int w, uint32_t need, float *v) {
    uint32_t all = 0, best = 0;
    int at = a;
    for (int i = from; i <= to; i++) all += h[i];
    for (int c = a; c <= b; c++) {
        uint32_t n = 0;
        for (int i = c - w < from ? from : c - w; i <= c + w && i <= to; i++) n += h[i];
        if (n > best) best = n, at = c;
    }
    if (!best || 20U * best < need * all) return false;
    uint32_t sum = 0;
    for (int i = at - w < from ? from : at - w; i <= at + w && i <= to; i++) sum += (uint32_t)h[i] * (uint32_t)i;
    *v = (float)sum / (float)best - 128.0f;
    return true;
}

void topbase(const uint16_t hist[256], struct topbase *t) {
    *t = (struct topbase){0};
    int lo = 0, hi = 255;
    while (lo < 255 && !hist[lo]) lo++;
    while (hi > lo && !hist[hi]) hi--;
    if (!hist[lo]) return;  // no values
    t->base = (float)(lo - 128);
    t->top = (float)(hi - 128);
    int span = hi - lo, mid = (lo + hi) / 2, w = span < 48 ? 2 : span / 24;
    uint32_t need = span < 56 ? 15U : 11U;  // 5 bins are more of a small swing
    if (span < TOPBASE_MIN_SWING) return;
    // Not within an eighth of the swing of the middle: noise about one level is densest there
    t->clear_base = level(hist, lo, mid, lo, mid - span / 8, w, need, &t->base);
    t->clear_top = level(hist, mid + 1, hi, mid + 1 + span / 8, hi, w, need, &t->top);
}
