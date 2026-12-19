#include "ctrfilter.h"

#include <stdbool.h>

// periods/span of a read against another's, cross-multiplied: no division, no zero span
static int agree(int16_t p1, int16_t s1, int16_t p2, int16_t s2) {
    bool e1 = p1 < 1 || s1 < 1, e2 = p2 < 1 || s2 < 1;
    if (e1 || e2) return e1 && e2;
    int64_t a = (int64_t)p1 * s2, b = (int64_t)p2 * s1;  // 64 bits: d * 100 passes 2^31 above 21.5 M
    int64_t d = a > b ? a - b : b - a, m = a > b ? a : b;
    return d * 100 <= m * CTR_AGREE_PCT;
}

unsigned ctr_pick(const int16_t *periods, const int16_t *span, unsigned n, unsigned *group) {
    unsigned best = n - 1, best_count = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned count = 0;
        for (unsigned j = 0; j < n; j++) count += (unsigned)agree(periods[i], span[i], periods[j], span[j]);
        if (count >= best_count) {  // later ones win ties
            best = i;
            best_count = count;
        }
    }
    if (group) *group = best_count;
    return best;
}
