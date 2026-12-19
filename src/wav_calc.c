#include "wav_calc.h"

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

uint32_t wav_extract(const int8_t *rec, uint8_t *dst, const struct wav_span *s, bool peak) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < s->sent; k++) {
        uint32_t a = s->first + k * s->stride, b = a + s->stride < s->end ? a + s->stride : s->end;
        if (peak && s->stride >= 2) {
            int8_t lo = rec[a], hi = rec[a];
            for (uint32_t i = a + 1; i < b; i++) {
                if (rec[i] < lo) lo = rec[i];
                if (rec[i] > hi) hi = rec[i];
            }
            dst[n++] = wav_byte(lo);
            dst[n++] = wav_byte(hi);
        } else {
            dst[n++] = wav_byte(rec[a]);
        }
    }
    return n;
}

static float sqrt_f(float x) {  // Newton: no libm in the firmware
    if (!(x > 0.0f)) return 0.0f;
    float r = x > 1.0f ? x : 1.0f;
    for (int i = 0; i < 24; i++) r = 0.5f * (r + x / r);
    return r;
}

void wav_measure(const int8_t *rec, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    for (int i = 0; i < 15; i++) m->v[i] = NANF;
    m->clipped = m->edge = false;
    if (end <= first) return;
    uint32_t n = end - first;
    float k = vdiv / 25.0f;  // volts a count
    int lo = rec[first], hi = rec[first];
    float sum = 0.0f, sq = 0.0f;
    for (uint32_t i = first; i < end; i++) {
        int c = rec[i];
        if (c < lo) lo = c;
        if (c > hi) hi = c;
        float d = (float)(c - pos);
        sum += d;
        sq += d * d;
    }
    float mean = sum / (float)n, ms = sq / (float)n;
    m->clipped = lo <= -128 || hi >= 127;
    m->v[1] = (float)(hi - lo) * k;            // peak to peak
    m->v[2] = sqrt_f(ms) * k;                  // RMS
    m->v[4] = mean * k;
    m->v[5] = (float)(lo - pos) * k;
    m->v[6] = (float)(hi - pos) * k;
    float ac = ms - mean * mean;
    m->v[7] = sqrt_f(ac) * k;                  // AC RMS
    // a Schmitt trigger at the middle of the swing, an eighth of it either side; at least 4 counts of swing
    int span = hi - lo;
    if (span < 4) return;
    float mid = (float)(lo + hi) * 0.5f, band = (float)span * 0.125f;
    bool high = (float)rec[first] > mid;
    uint32_t edges = 0, hi_count = 0, in_cycles = 0, last_edge = 0, first_edge = 0;
    float t_first = 0.0f, t_last = 0.0f, top_sum = 0.0f, bot_sum = 0.0f;
    uint32_t top_n = 0, bot_n = 0;
    for (uint32_t i = first; i < end; i++) {
        float c = (float)rec[i];
        if (c > mid) {
            top_sum += c;
            top_n++;
        } else {
            bot_sum += c;
            bot_n++;
        }
        if (!high && c > mid + band) {  // a rising edge: where the line crosses the middle, between this and the last sample
            float t = (float)i;
            if (i > first && (float)rec[i - 1] < mid) t = (float)(i - 1) + (mid - (float)rec[i - 1]) / (c - (float)rec[i - 1]);
            if (edges == 0) {
                t_first = t;
                first_edge = i;
            }
            t_last = t;
            last_edge = i;
            edges++;
            high = true;
        } else if (high && c < mid - band) {
            high = false;
        }
    }
    m->v[9] = (float)edges;
    if (edges >= 2) {
        float period = (t_last - t_first) / (float)(edges - 1U) / rate;
        m->v[3] = period;
        m->v[0] = 1.0f / period;
        m->edge = true;
        for (uint32_t i = first_edge; i < last_edge; i++) {  // whole cycles only
            in_cycles++;
            if ((float)rec[i] > mid) hi_count++;
        }
        if (in_cycles) m->v[8] = 100.0f * (float)hi_count / (float)in_cycles;
    }
    if (top_n && bot_n) {
        float top = top_sum / (float)top_n, bot = bot_sum / (float)bot_n;
        m->v[12] = (top - bot) * k;
        m->v[13] = (top - (float)pos) * k;
        m->v[14] = (bot - (float)pos) * k;
    }
}
