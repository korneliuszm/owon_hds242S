// IR remote codes on a receiver module's output (low while carrier is received): NEC, RC-5, RC-6 (decode.h).
// Formats and windows as OpenOSC's ir.cpp (Vishay 80071, TI SLAA644B, SB-Projects' RC-6 page).
#include "decode.h"

struct ir {
    const struct dig *d;
    float us;  // samples per microsecond
    struct dec_result *r;
};

static bool near(float t, float c) { return t >= 0.75f * c - 1.0f && t <= 1.25f * c + 1.0f; }
static uint32_t edge(const struct dig *d, uint32_t p) { return dig_find(d, p, !dig_at(d, p)); }

// NEC: a leader burst of 6.75 ms or more, its space 4.5 ms (a frame) or 2.25 ms (a repeat), 32 bits by distance
static uint32_t nec(struct ir *x, uint32_t fall, uint32_t rise) {
    const struct dig *d = x->d;
    float us = x->us;
    unsigned hf = DEC_F_START | (near((float)(rise - fall), 9000 * us) ? 0U : DEC_F_FRAMING);
    uint32_t f = dig_find(d, rise, 0);
    if (f >= d->n) {  // the frame is past the record
        dec_push(x->r, fall, d->n - 1, IR_NEC, hf | DEC_F_FRAMING);
        return d->n;
    }
    float space = (float)(f - rise);
    uint32_t r2 = dig_find(d, f, 1);
    if (space < 3375 * us) {
        if (!near(space, 2250 * us)) hf |= DEC_F_FRAMING;
        if (r2 >= d->n) {
            r2 = d->n;
            hf |= DEC_F_FRAMING;
        } else if (!near((float)(r2 - f), 560 * us)) hf |= DEC_F_FRAMING;
        dec_push(x->r, fall, r2 - 1, IR_REPEAT, hf);
        return r2;
    }
    if (!near(space, 4500 * us)) hf |= DEC_F_FRAMING;
    uint32_t v = 0, last = f, end;
    unsigned bits = 0, df = DEC_F_STOP;
    for (;;) {
        if (r2 >= d->n) {  // cut inside a burst
            end = d->n;
            df |= DEC_F_FRAMING;
            break;
        }
        float b = (float)(r2 - last);
        if (b < 280 * us - 1 || b > 1120 * us + 1) df |= DEC_F_FRAMING;
        end = r2;
        if (bits == 32) break;  // the tail burst
        uint32_t f2 = dig_find(d, r2, 0);
        float dist = (float)(f2 - last);
        if (f2 >= d->n || dist > 2812.5f * us + 1) {  // no bit: short, or cut
            df |= DEC_F_FRAMING;
            break;
        }
        bool one = dist >= 1687.5f * us;
        if (!near(dist, (one ? 2250 : 1125) * us)) df |= DEC_F_FRAMING;
        v |= (uint32_t)one << bits++;
        last = f2;
        r2 = dig_find(d, f2, 1);
    }
    if (bits == 32) {
        if ((uint8_t)~(v >> 16) != (uint8_t)(v >> 24)) df |= DEC_F_PARITY;  // the command's inverse
        if ((uint8_t)~v != (uint8_t)(v >> 8)) df |= DEC_F_EXT;                // a 16-bit address
    } else {  // short: the bytes as received, the first in the top byte
        unsigned bytes = bits ? (bits + 7) / 8 : 1;
        uint32_t w = 0;
        for (unsigned i = 0; i < bytes; i++) w = w << 8 | (v >> 8 * i & 0xFFU);
        v = w << 8 * (4 - bytes);
        df |= 1U << IR_KIND_SHIFT | (bytes - 1) << IR_BYTES_SHIFT;
    }
    dec_push(x->r, fall, f - 1, IR_NEC | bits << 16, hf);
    dec_push(x->r, f, end - 1, v, df);
    return end;
}

// RC-5: 14 Manchester bits of 2 x 889 us MSB first (1: space, burst), S1 S2 toggle, 5 address and 6 command bits
static unsigned halves(float t, float h) { return t >= 0.75f * h && t <= 1.25f * h ? 1 : t >= 1.5f * h && t <= 2.5f * h ? 2 : 0; }

static uint32_t rc5(struct ir *x, uint32_t fall, uint32_t rise, uint32_t idle) {
    const struct dig *d = x->d;
    float h = 889 * x->us;
    if ((float)idle <= 2.5f * h + 1 || !halves((float)(rise - fall), h)) return 0;
    uint32_t shift = 1, last = fall, mid = fall, e = fall;
    unsigned count = 1, phase = 0;
    while (count < 14) {  // an edge at an even half bit is a bit's middle (a fall a 1), at an odd one a boundary
        e = edge(d, e);
        if (e >= d->n) return 0;
        unsigned k = halves((float)(e - last), h);
        if (!k) return 0;
        phase += k;
        last = e;
        if (phase & 1U) continue;
        shift = shift << 1 | !dig_at(d, e);
        count++;
        mid = e;
    }
    uint32_t end = mid + (uint32_t)h;
    if (shift & 1U) {  // a last 1 ends with its burst's rise
        e = dig_find(d, e, 1);
        if (e >= d->n || halves((float)(e - last), h) != 1) return 0;
        end = last = e;
    }
    uint32_t f = dig_find(d, last + 1, 0);
    if (f < d->n && (float)(f - last) <= 2.5f * h + 1) return 0;  // a 15th bit: no RC-5 frame
    if (end > d->n) end = d->n;
    uint32_t first = fall > (uint32_t)h ? fall - (uint32_t)h : 0, cmd = (shift & 0x3FU) | (shift >> 12 & 1U ? 0 : 0x40U);
    uint32_t split = first + (uint32_t)(6 * h);
    dec_push(x->r, first, split - 1, IR_RC5 | (shift >> 11 & 1U) << 8 | 14U << 16, DEC_F_START);
    dec_push(x->r, split, end - 1, (shift >> 6 & 0x1FU) << 8 | cmd,
             DEC_F_STOP | (cmd & 0x40U ? DEC_F_EXT : 0U) | IR_RC5 << IR_KIND_SHIFT);
    return end;
}

// RC-6: unit t = 444 us; a leader of 6t burst and 2t space, start bit, 3 mode bits, a toggle bit of 4t, data bits
// (a 1: burst then space); mode 0 has 16 data bits (address, command), other modes up to 32 shown by position
struct rc6 {
    unsigned units, header, bits;
    bool half;
    uint32_t data;
};

static bool rc6_unit(struct rc6 *s, bool burst) {
    unsigned at = s->units++;
    bool wide = at >= 8 && at < 12;
    unsigned part = wide ? at - 8 : at & 1U;
    if (part == 0) {
        s->half = burst;
        return true;
    }
    if (wide && part == 1) return burst == s->half;
    if (burst == s->half) return false;  // both halves alike: no bit
    if (wide && part == 2) return true;
    if (at < 12) {
        s->header = s->header << 1 | s->half;
        return true;
    }
    if (s->bits == 32) return false;
    s->data = s->data << 1 | s->half;
    s->bits++;
    return true;
}

static unsigned units(float t, float u) { return t < 0.5f * u ? 0 : t < 1.5f * u ? 1 : t < 2.5f * u ? 2 : t < 3.5f * u ? 3 : 4; }

static uint32_t rc6(struct ir *x, uint32_t fall, uint32_t rise, uint32_t idle) {
    const struct dig *d = x->d;
    float u = 444.444f * x->us, lead = (float)(rise - fall);
    if ((float)idle <= 3.5f * u + 1 || lead < 2222 * x->us || lead > 7.5f * u + 1) return 0;
    uint32_t start = dig_find(d, rise, 0), last = start;
    if (start >= d->n || units((float)(start - rise), u) != 2) return 0;
    struct rc6 s = {0};
    for (;;) {
        bool burst = !dig_at(d, last);
        uint32_t nx = edge(d, last);
        if (nx >= d->n) {
            if (burst) return 0;  // cut inside a burst
            break;
        }
        unsigned k = units((float)(nx - last), u);
        if (!burst && k == 4) break;  // the idle line after the frame
        if (!k || k == 4) return 0;
        while (k--)
            if (!rc6_unit(&s, burst)) return 0;
        last = nx;
    }
    if (s.units < 12) return 0;
    uint32_t end = last;
    if (s.units & 1U) {  // a last 1 ends in space: its second half is the idle line
        if (!s.half || !rc6_unit(&s, false)) return 0;
        end += (uint32_t)u;
    }
    unsigned mode = s.header >> 1 & 7U;
    if (mode ? !s.bits : s.bits != 16) return 0;
    if (end > d->n) end = d->n;
    uint32_t split = start + (uint32_t)(12 * u);
    if (split >= end) split = end - 1U;  // fast units within tolerance: the data still gets its own sample
    dec_push(x->r, fall, split - 1, IR_RC6 | (s.header & 1U) << 8 | mode << 12 | s.bits << 16, DEC_F_START);
    unsigned bytes = (s.bits + 7) / 8;  // the bits left-aligned in whole bytes
    dec_push(x->r, split, end - 1, s.data << (8 * bytes - s.bits),
             DEC_F_STOP | (mode ? DEC_F_EXT : 0U) | IR_RC6 << IR_KIND_SHIFT | (bytes - 1) << IR_BYTES_SHIFT);
    return end;
}

int ir_decode(const struct dig *d, float spus, struct dec_result *r) {
    dec_reset(r);
    if (560 * spus < IR_MIN_SAMPLES) return -1;
    struct ir x = {d, spus, r};
    uint32_t idle_from = 0, p = dig_at(d, 0) ? 0 : dig_find(d, 0, 1);  // a burst from the record's start: unknown
    for (uint32_t fall = dig_find(d, p, 0); fall < d->n; fall = dig_find(d, p, 0)) {
        uint32_t rise = dig_find(d, fall, 1);
        if (rise >= d->n) {
            if ((float)(d->n - fall) >= 6750 * spus) dec_push(r, fall, d->n - 1, IR_NEC, DEC_F_START | DEC_F_FRAMING);
            break;
        }
        uint32_t end = (float)(rise - fall) >= 6750 * spus ? nec(&x, fall, rise) : 0;
        if (!end) end = rc5(&x, fall, rise, fall - idle_from);
        if (!end) end = rc6(&x, fall, rise, fall - idle_from);
        p = end ? end : rise;  // a burst outside any frame is skipped
        idle_from = p;
    }
    return r->n;
}
