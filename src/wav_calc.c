#include "wav_calc.h"

#include "topbase.h"

#include <stddef.h>

#define NANF __builtin_nanf("")

struct wav_span wav_span(uint32_t start, uint32_t stop, uint32_t points, uint32_t samples) {
    if (!start) start = 1;  // unset
    uint32_t end = stop ? stop : samples, first = start - 1U;
    bool range = start <= end && end <= samples;
    uint32_t stride = points && range && end - first > points ? (end - first + points - 1U) / points : 1U;
    struct wav_span s = {first, end, stride, range ? (end - first + stride - 1U) / stride : 0, range};
    return s;
}

uint8_t wav_byte(int8_t count) {
    int v = count * 16;
    v = (v + (v >= 0 ? 7 : -7)) / 15;  // round to nearest, halves away from zero
    if (v > 127) v = 127;
    if (v < -128) v = -128;
    return (uint8_t)(v + 128);
}

bool wav_columns(const uint8_t *cols, uint32_t n, uint8_t *dst, const struct wav_span *s, int32_t ref, float at, float per) {
    int32_t first = (int32_t)s->first - ref, last = (int32_t)s->end - 1 - ref, step = (int32_t)s->stride;
    if (!(at + (float)first * per >= 0 && at + (float)last * per < (float)n)) return false;
    for (int32_t a = first; a <= last; a += step) {
        int32_t b = a + step - 1 < last ? a + step - 1 : last;
        uint32_t c = (uint32_t)(at + (float)a * per), end = (uint32_t)(at + (float)b * per);
        uint8_t lo = cols[2 * c], hi = cols[2 * c + 1];
        while (++c <= end) {
            lo = cols[2 * c] < lo ? cols[2 * c] : lo;
            hi = cols[2 * c + 1] > hi ? cols[2 * c + 1] : hi;
        }
        *dst++ = lo;
        *dst++ = hi;
    }
    return true;
}

int wav_mode(int asked, uint32_t stride) {
    while (asked && stride < (1U << asked)) asked--;
    return asked;
}

uint32_t wav_extract(const int8_t *rec, uint8_t *dst, const struct wav_span *s, int mode) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < s->sent; k++) {
        uint32_t a = s->first + k * s->stride, b = a + s->stride < s->end ? a + s->stride : s->end;
        if (mode) {
            int8_t lo = rec[a], hi = rec[a];
            int32_t sum = 0;
            for (uint32_t i = a; i < b; i++) {
                if (rec[i] < lo) lo = rec[i];
                if (rec[i] > hi) hi = rec[i];
                if (mode == WAV_MEAN) sum += wav_byte(rec[i]) - 128;
            }
            dst[n++] = wav_byte(lo);
            dst[n++] = wav_byte(hi);
            if (mode == WAV_MEAN) {
                uint16_t mean = (uint16_t)(int16_t)(sum * 256 / (int32_t)(b - a));  // C's division truncates toward zero
                dst[n++] = (uint8_t)mean;
                dst[n++] = (uint8_t)(mean >> 8);
            }
        } else {
            dst[n++] = wav_byte(rec[a]);
        }
    }
    return n;
}

void wav_blank(uint8_t *dst, uint32_t bytes, int mode) {
    for (uint32_t i = 0; i < bytes; i++) dst[i] = mode == WAV_MEAN && (i & 2U) ? 0 : 128;
}

static float sqrt_f(float x) {  // Newton: no libm in the firmware
    if (!(x > 0.0f)) return 0.0f;
    float r = x > 1.0f ? x : 1.0f;
    for (int i = 0; i < 24; i++) r = 0.5f * (r + x / r);
    return r;
}

void wav_measure(const int8_t *rec, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    struct wav_acc a;
    wav_acc_begin(&a, pos);
    if (end > first) wav_acc_levels(&a, rec + first, end - first);
    wav_acc_middle(&a);
    if (end > first) wav_acc_edges(&a, rec + first, end - first);
    wav_acc_end(&a, rate, vdiv, m);
}

void wav_acc_begin(struct wav_acc *a, int pos) { *a = (struct wav_acc){.lo = INT8_MAX, .hi = INT8_MIN, .pos = pos}; }

void wav_acc_levels(struct wav_acc *a, const int8_t *rec, uint32_t n) {
    int32_t sum = 0;
    for (uint32_t i = 0; i < n; i++) {
        int c = rec[i], d = c - a->pos;
        if (c < a->lo) a->lo = c;
        if (c > a->hi) a->hi = c;
        sum += d;
        a->sq += (uint32_t)(d * d);
        uint16_t *h = &a->hist[c + 128];
        if (*h != UINT16_MAX) ++*h;
    }
    a->sum += sum;
    a->n += n;
}

// A Schmitt trigger at the middle of the swing, an eighth of it either side; at least 4 counts of swing
void wav_acc_middle(struct wav_acc *a) {
    int span = a->hi - a->lo;
    a->edges_on = a->n && span >= 4;
    a->mid = (float)(a->lo + a->hi) * 0.5f;
    a->band = (float)span * 0.125f;
}

void wav_acc_edges(struct wav_acc *a, const int8_t *rec, uint32_t n) {
    if (!a->edges_on) return;
    if (a->at == 0) a->high = (float)rec[0] > a->mid;
    for (uint32_t k = 0; k < n; k++, a->at++) {
        float c = (float)rec[k];
        if (!a->high && c > a->mid + a->band) {  // a rising edge: where the line crosses the middle
            float t = (float)a->at;
            if (a->at > 0 && a->prev < a->mid) t = (float)(a->at - 1U) + (a->mid - a->prev) / (c - a->prev);
            if (a->edges == 0) {
                a->t_first = t;
                a->first_edge = a->at;
                a->high_n = 0;
            }
            a->t_last = t;
            a->last_edge = a->at;
            a->high_last = a->high_n;  // whole cycles only: the samples above the middle before this edge
            a->edges++;
            a->high = true;
        } else if (a->high && c < a->mid - a->band) {
            a->high = false;
        }
        if (c > a->mid) a->high_n++;
        a->prev = c;
    }
}

void wav_acc_end(const struct wav_acc *a, float rate, float vdiv, struct wav_meas *m) {
    for (int i = 0; i < 15; i++) m->v[i] = NANF;
    m->clipped = m->edge = false;
    if (!a->n) return;
    float k = vdiv / 25.0f;  // volts a count
    float pos = (float)a->pos, mean = (float)a->sum / (float)a->n, ms = (float)a->sq / (float)a->n;
    m->clipped = a->lo <= -128 || a->hi >= 127;
    m->v[1] = (float)(a->hi - a->lo) * k;      // peak to peak
    m->v[2] = sqrt_f(ms) * k;                  // RMS
    m->v[4] = mean * k;
    m->v[5] = ((float)a->lo - pos) * k;
    m->v[6] = ((float)a->hi - pos) * k;
    float ac = ms - mean * mean;
    m->v[7] = sqrt_f(ac) * k;                  // AC RMS
    if (!a->edges_on) return;
    m->v[9] = (float)a->edges;
    if (a->edges >= 2) {
        float period = (a->t_last - a->t_first) / (float)(a->edges - 1U) / rate;
        m->v[3] = period;
        m->v[0] = 1.0f / period;
        m->edge = true;
        uint32_t cycles = a->last_edge - a->first_edge;
        if (cycles) m->v[8] = 100.0f * (float)a->high_last / (float)cycles;
    }
    struct topbase t;
    topbase(a->hist, &t);
    m->v[12] = (t.top - t.base) * k;
    m->v[13] = (t.top - pos) * k;
    m->v[14] = (t.base - pos) * k;
}
