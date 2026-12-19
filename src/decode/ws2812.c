// WS2812 / WS2812B LEDs on DIN (idle low): bits by their high time, 24 a LED, a reset of 50 us or more (decode.h).
// Limits as OpenOSC's ws2812.cpp (the WS2812B datasheet: T0H 0.4 us, T1H 0.8 us +-150 ns, a bit 1.25 us +-600 ns).
#include "decode.h"

struct ws {
    struct dec_result *r;
    unsigned led, bits, flags;
    uint32_t shift, first;
};

static void emit(struct ws *w, uint32_t last, unsigned flags) {
    if (w->led < 255) w->led++;
    uint32_t v = (w->shift << (24 - w->bits) & 0xFFFFFFU) | (uint32_t)w->led << 24;
    dec_push(w->r, w->first, last - 1, v, w->flags | flags);
    w->bits = w->flags = 0;
    w->shift = 0;
}

int ws2812_decode(const struct dig *d, float spus, struct dec_result *r) {
    dec_reset(r);
    if (0.4f * spus < WS2812_MIN_SAMPLES) return -1;
    float reset = 50 * spus - 1, decide = 0.6f * spus - 0.01f, gap_lo = 0.55f * spus, gap_hi = 0.65f * spus;
    float high_min = 0.25f * spus - 1, high_max = 0.95f * spus + 1, bit_min = 0.65f * spus - 1, bit_max = 1.85f * spus + 1;
    struct ws w = {r, 0, 0, 0, 0, 0};
    bool frame = false;  // after a reset: the next bit is LED 1's first
    uint32_t last_rise = 0, fall = dig_at(d, 0) ? dig_find(d, 0, 0) : 0;  // high at the start: inside a bit
    while (fall < d->n) {
        uint32_t rise = dig_find(d, fall, 1);
        if (rise >= d->n) break;
        if ((float)(rise - fall) >= reset) {  // a new refresh cycle: a LED left short ends at its last fall
            if (frame && w.bits) emit(&w, fall, w.bits < 24 ? DEC_F_FRAMING : 0U);
            frame = true;
            w.led = w.bits = w.flags = 0;
            w.shift = 0;
        } else if (frame && w.bits) {  // the bit before ends here
            float bit = (float)(rise - last_rise);
            if (bit < bit_min || bit > bit_max) w.flags |= DEC_F_FRAMING;
            if (w.bits == 24) emit(&w, rise, 0);
        }
        last_rise = rise;
        uint32_t f2 = dig_find(d, rise, 0);
        if (f2 >= d->n) {  // the record ends inside a bit
            if (frame && w.bits) emit(&w, w.bits == 24 ? rise : d->n, w.bits == 24 ? 0U : DEC_F_FRAMING);
            return r->n;
        }
        if (frame) {
            float high = (float)(f2 - rise);
            if (high < high_min || high > high_max) w.flags |= DEC_F_FRAMING;
            if (high > gap_lo && high < gap_hi) w.flags |= DEC_F_PARITY;  // between the two codes
            if (!w.bits) w.first = rise;
            w.shift = w.shift << 1 | (high >= decide);
            w.bits++;
        }
        fall = f2;
    }
    if (frame && w.bits) emit(&w, w.bits == 24 ? fall : d->n, w.bits == 24 ? 0U : DEC_F_FRAMING);
    return r->n;
}
