#include "autouart.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

static const unsigned standards[] = {300,   1200,   2400,   4800,   9600,   19200,   38400,
                                     57600, 115200, 230400, 460800, 921600, 1000000, 2000000,
                                     10400, 31250,  74880,  100000, 250000, 420000,  1500000};
static const struct uart_fmt quick[] = {{8, 0, 1}, {8, 2, 1}, {8, 1, 1}, {7, 2, 1}, {8, 0, 2}};

// Split the amplitude histogram into two clusters. Use their spread only for timing.
// Trial decoding keeps the ordinary receiver's exact switching points.
static bool timing_levels(const int8_t *raw, unsigned n, uint16_t *hist, struct dig_level *lv) {
    for (unsigned i = 0; i < n; i++)
        hist[raw[i] + 128]++;
    int mid = (lv->low + lv->high) / 2, mean[2] = {0};
    unsigned count[2] = {0};
    for (int pass = 0; pass < 4; pass++) {
        int sum[2] = {0};
        count[0] = count[1] = 0;
        for (int i = -128; i < 128; i++) {
            int side = i > mid;
            sum[side] += i * hist[i + 128];
            count[side] += hist[i + 128];
        }
        if (!count[0] || !count[1]) return false;
        for (int i = 0; i < 2; i++)
            mean[i] = sum[i] / (int)count[i];
        int next = (mean[0] + mean[1]) / 2;
        if (next == mid) break;
        mid = next;
    }
    unsigned dev[2] = {0};
    for (int i = -128; i < 128; i++) {
        int side = i > mid, d = i - mean[side];
        dev[side] += (d < 0 ? -d : d) * hist[i + 128];
    }
    int noise = 1 + dev[0] / count[0] + dev[1] / count[1];
    int swing = mean[1] - mean[0];
    if (swing < DIG_MIN_SWING || swing < 4 * noise) return false;
    lv->low = mean[0];
    lv->high = mean[1];
    lv->lo = mid - noise;
    lv->hi = mid + noise;
    return true;
}

void au_begin(struct au_work *w, struct au_result *r, const int8_t *raw, unsigned n, float fs, bool deep) {
    *r = (struct au_result){.fs = fs, .reason = "No activity"};
    memset(w, 0, sizeof *w);
    w->n = n;
    w->deep = deep;
    if (!n || n > 8000 || !(fs > 0 && fs <= 1e9f) || !raw) return;
    if (!dig_levels(raw, n, &r->level)) {
        if (r->level.high != r->level.low) r->reason = "Low signal";
        return;
    }
    if (r->level.low <= -127 || r->level.high >= 127) {
        r->reason = "Clipping";
        return;
    }
    struct dig_level timing = r->level;
    if (!timing_levels(raw, n, w->gaps, &timing)) {
        r->reason = "Low signal / noise";
        return;
    }
    r->level.low = timing.low;
    r->level.high = timing.high;
    dig_threshold(raw, n, &timing, false, w->bits[1]);
    // Use the ordinary receiver's thresholds for trials, including its response to glitches.
    dig_threshold(raw, n, &r->level, false, w->bits[0]);
    struct dig d = {w->bits[1], n};
    unsigned last = 0;
    for (unsigned i = 1; i < n; i++) {
        if (dig_at(&d, i) == dig_at(&d, i - 1)) continue;
        if (i + 1 >= n || dig_at(&d, i + 1) != dig_at(&d, i)) {
            i++;
            continue;
        }
        if (last) {
            if (w->ng < 512) w->gaps[w->ng++] = (uint16_t)(i - last);
            else
                r->limited = true;
        }
        last = i;
        w->edges++;
    }
    for (unsigned i = 0; i < (n + 7) / 8; i++)
        w->bits[1][i] = (uint8_t)~w->bits[0][i];
    unsigned short_runs = 0;
    for (unsigned i = 0; i < w->ng; i++)
        short_runs += w->gaps[i] < 15;
    if (short_runs * 5 > w->ng) {
        r->reason = "Shorten timebase";
        return;
    }
    if (w->ng < 4) {
        r->reason = "Too few frames";
        return;
    }
    r->reason = NULL;
}

// Least-squares refinement on inliers. Long idle and BREAK never pull the estimate.
static void hypothesis(struct au_work *w, struct au_result *r, float p, unsigned standard) {
    if (p < 15.5f || p * 21 > w->n) return;
    float fit = 0;
    for (int pass = 0; pass < 3; pass++) {
        float sum = 0, den = 0, err = 0;
        unsigned used = 0;
        for (unsigned j = 0; j < w->ng; j++) {
            float v = w->gaps[j] / p;
            unsigned k = (unsigned)(v + .5f);
            if (k > 12) continue;
            float e = fabsf(v - k);
            used++;
            if (!k || e > .24f) {
                err += 1;
                continue;
            }
            err += e * 3;
            sum += w->gaps[j] * k;
            den += k * k;
        }
        if (!den || used < 4) return;
        fit = 1 - err / used;
        p = sum / den;
    }
    if (fit < .65f || p < 15.5f || (standard && fabsf(r->fs / p / standard - 1) > .04f)) return;
    unsigned measured = (unsigned)(r->fs / p + .5f);
    if (measured < 50 || measured > 10000000) return;
    unsigned b = standard ? standard : measured;
    for (unsigned i = 0; i < w->nr; i++) {
        struct au_rate *a = &w->rates[i];
        if (a->baud == b || (a->custom && !standard && fabsf((float)b / a->baud - 1) < .005f)) {
            if (a->fit >= fit) return;
            *a = (struct au_rate){fit, b, measured, !standard};
            return;
        }
    }
    unsigned at = w->nr;
    if (at == 8) {
        at = 0;
        for (unsigned i = 1; i < 8; i++)
            if (w->rates[i].fit < w->rates[at].fit) at = i;
        if (w->rates[at].fit >= fit) return;
    } else
        w->nr++;
    w->rates[at] = (struct au_rate){fit, b, measured, !standard};
}

static void rank_match(struct au_result *r, struct au_match m) {
    // A fitted version of a preset is useful only when the preset loses frames or bytes.
    for (unsigned j = 0; j < r->count; j++) {
        struct au_match *b = &r->best[j];
        if (m.inv != b->inv || m.fmt.bits != b->fmt.bits || m.fmt.parity != b->fmt.parity ||
            m.fmt.stop != b->fmt.stop || fabsf((float)m.baud / b->baud - 1) > .005f) continue;
        if (b->score > m.score || (b->score == m.score && (!b->custom || m.custom))) return;
        r->count--;
        for (; j < r->count; j++) r->best[j] = r->best[j + 1];
        break;
    }
    unsigned i = 0;
    while (i < r->count) {
        struct au_match *b = &r->best[i];
        if (b->score < m.score || (b->score == m.score && !b->fmt.parity && m.fmt.parity && b->fmt.bits < 8)) break;
        i++;
    }
    if (i >= AU_KEEP) return;
    if (r->count < AU_KEEP) r->count++;
    for (unsigned j = r->count - 1; j > i; j--)
        r->best[j] = r->best[j - 1];
    r->best[i] = m;
}

bool au_step(struct au_work *w, struct au_result *r) {
    if (r->reason) return false;
    unsigned ns = w->deep ? sizeof standards / sizeof *standards : 14;
    unsigned seeds = w->deep ? (w->ng < 32 ? w->ng : 32) * 10 : 0;
    if (w->seed < ns + seeds) {
        for (int batch = 0; batch < 8 && w->seed < ns + seeds; batch++) {
            unsigned s = w->seed++;
            if (s < ns) hypothesis(w, r, r->fs / standards[s], standards[s]);
            else {
                unsigned k = s - ns;
                hypothesis(w, r, (float)w->gaps[(k / 10) * w->ng / (seeds / 10)] / (1 + k % 10), 0);
            }
        }
        return true;
    }
    unsigned nf = w->deep ? 24 : 5;
    if (w->trial >= 2 * nf * w->nr) {
        if (!r->count) r->reason = w->nr ? "Too few valid frames" : "Check timebase / signal";
        else
            r->multiple = r->count > 1 && r->best[0].score - r->best[1].score <= 2;
        return false;
    }
    unsigned t = w->trial++, f = (t / 2) % nf;
    struct au_rate a = w->rates[t / (2 * nf)];
    struct au_match m = {.baud = a.baud, .measured = a.measured, .custom = a.custom, .inv = t % 2};
    m.fmt = w->deep ? (struct uart_fmt){8 - f / 6, (f / 2) % 3, 1 + f % 2} : quick[f];
    struct dig d = {w->bits[m.inv], w->n};
    struct uart_trial_stats *s = &m.stats;
    uart_trial(&d, r->fs / m.baud, &m.fmt, s);
    if (!a.custom && m.baud != m.measured && (s->valid != s->full || s->valid < 3)) {
        struct uart_trial_stats fitted;
        uart_trial(&d, r->fs / m.measured, &m.fmt, &fitted);
        if (fitted.valid > s->valid && fitted.full - fitted.valid <= s->full - s->valid) {
            *s = fitted;
            m.baud = m.measured;
            m.custom = true;
        }
    }
    if (s->valid < 3 || 4 * s->valid < 3 * s->full) return true;
    float cover = (float)s->edges / w->edges;
    if (cover < .55f) return true;
    float score = 30 * a.fit + 35 * (float)s->valid / s->full + 20 * (cover > 1 ? 1 : cover) +
                  10 * (s->valid >= 24 ? 1 : s->valid / 24.f);
    m.score = (uint8_t)(score * 100 / 95 + .5f);
    if (m.score >= 75) rank_match(r, m);
    return true;
}
