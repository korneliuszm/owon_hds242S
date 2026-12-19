// SPI without chip select: data taken on the mode's sampling edge, words split at clock gaps
#include "decode.h"

int spi_decode(const struct dig *clk, const struct dig *data, const struct spi_cfg *c, struct dec_result *r) {
    dec_reset(r);
    if (c->mode > 3 || c->bits < 1 || c->bits > 8) return -1;
    uint32_t n = clk->n < data->n ? clk->n : data->n;
    int rise = c->mode == 0 || c->mode == 3;
    unsigned nbits = 0, v = 0;
    uint32_t first = 0, last = 0, period = 0;
    bool seen = false;
    for (uint32_t i = 1; i < n; i++) {
        int a = dig_at(clk, i - 1), b = dig_at(clk, i);
        if (a == b || b != rise) continue;
        if (seen && period && i - last > period * 5 / 2) {  // gap: a new word; the open one was cut short
            if (nbits) dec_push(r, first, last, (uint8_t)v, DEC_F_FRAMING);
            nbits = 0;
        } else if (seen) {
            period = i - last;
        }
        seen = true;
        int bit = dig_at(data, i);
        if (nbits == 0) {
            first = i;
            v = 0;
        }
        v |= c->lsb_first ? (unsigned)bit << nbits : (unsigned)bit << (c->bits - 1 - nbits);
        last = i;
        if (++nbits == c->bits) {
            dec_push(r, first, last, (uint8_t)v, 0);
            nbits = 0;
        }
    }
    if (nbits) dec_push(r, first, last, (uint8_t)v, DEC_F_FRAMING);
    return r->n;
}
