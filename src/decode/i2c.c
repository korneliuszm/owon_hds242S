// I2C: SDA sampled on each SCL rise; SDA edges while SCL stays high are START (falling) and STOP (rising)
#include "decode.h"

int i2c_decode(const struct dig *sda, const struct dig *scl, struct dec_result *r) {
    dec_reset(r);
    uint32_t n = sda->n < scl->n ? sda->n : scl->n;
    bool in_frame = false, started = false, first = false;
    unsigned nbits = 0, v = 0;
    uint32_t byte_start = 0;
    int open = -1;  // item whose end moves to the SCL fall after its ACK clock
    for (uint32_t i = 1; i < n; i++) {
        int c0 = dig_at(scl, i - 1), c = dig_at(scl, i), d0 = dig_at(sda, i - 1), d = dig_at(sda, i);
        if (open >= 0 && c0 && !c) {
            r->item[open].end = (uint16_t)(i - 1);
            open = -1;
        }
        if (c0 && c && d0 != d) {
            // One clock is normal: SCL rises before SDA moves for a repeated START or a STOP
            if (nbits > 1) dec_push(r, byte_start, i, (uint8_t)(v << (8 - nbits)), DEC_F_FRAMING);
            nbits = 0;
            v = 0;
            open = -1;
            if (!d) {  // START or repeated START
                in_frame = started = first = true;
            } else {  // STOP
                if (r->n) r->item[r->n - 1].flags |= DEC_F_STOP;
                in_frame = false;
            }
            continue;
        }
        if (!in_frame || c0 || !c) continue;
        if (nbits < 8) {  // SCL rise: a data bit, MSB first
            if (nbits == 0) byte_start = i;
            v = v << 1 | (unsigned)d;
            nbits++;
            continue;
        }
        uint8_t flags = (uint8_t)(d ? 0 : DEC_F_ACK);  // ninth clock
        if (started) flags |= DEC_F_START;
        if (first) flags |= (uint8_t)(DEC_F_ADDR | (v & 1U ? DEC_F_READ : 0));
        dec_push(r, byte_start, i, (uint8_t)v, flags);
        if (r->n && !r->overflow) open = r->n - 1;
        started = first = false;
        nbits = 0;
        v = 0;
    }
    return r->n;
}
