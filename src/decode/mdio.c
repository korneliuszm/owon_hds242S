// MDIO / MDC (IEEE 802.3 clause 22, and clause 45 frames by position): MDIO as it was before MDC's rising edge (decode.h)
#include "decode.h"

int mdio_decode(const struct dig *mdc, const struct dig *mdio, struct dec_result *r) {
    dec_reset(r);
    uint32_t n = mdc->n < mdio->n ? mdc->n : mdio->n, shortest = n;
    for (uint32_t e = dig_find(mdc, 0, !dig_at(mdc, 0)); e < n;) {  // the shortest whole half period
        uint32_t next = dig_find(mdc, e, !dig_at(mdc, e));
        if (next < n && next - e < shortest) shortest = next - e;
        e = next;
    }
    if (shortest < MDIO_MIN_HALF) return -1;
    unsigned bits = 0;
    bool framing = false, idle = false;  // idle: a 1 since the last frame (a frame needs one before its start)
    uint32_t shift = 0, first = 0, mid = 0;
    uint32_t rise = dig_at(mdc, 0) ? dig_find(mdc, dig_find(mdc, 0, 0), 1) : dig_find(mdc, 0, 1);
    for (; rise < n; rise = dig_find(mdc, dig_find(mdc, rise, 0), 1)) {
        // The last low sample: a PHY may change MDIO right after the edge, which a slow one shows late. A record that
        // begins high waits for the next rise, so there always is one (rise >= 1)
        unsigned b = dig_at(mdio, rise - 1U);
        if (!bits) {  // outside a frame: a 0 after an idle 1 is the start's first bit
            if (b) {
                idle = true;
                continue;
            }
            if (!idle) continue;
            framing = false;
            first = rise;
            bits = 1;
            shift = 0;
            continue;
        }
        shift = shift << 1 | b;
        if (++bits == 16) mid = rise;  // the turnaround's last bit: the data follow
        if (bits < 32) continue;
        unsigned st = shift >> 30 & 1U, op = shift >> 28 & 3U, phy = shift >> 23 & 31U, reg = shift >> 18 & 31U,
                 ta = shift >> 16 & 3U;
        unsigned hf = DEC_F_ADDR | (op & 2U ? DEC_F_READ : 0U), df = DEC_F_STOP;
        if (!st) {
            hf |= DEC_F_EXT;  // ST 00: clause 45, fields by position
            df |= DEC_F_ACK;
        } else if (op == 1 || op == 2) {
            if (op == 1 && ta != 2U) framing = true;  // a write's turnaround is 10
            if (op == 1 || !(ta & 1U)) df |= DEC_F_ACK;  // a read: the PHY drives the turnaround's second bit low
        } else {
            framing = true;  // op 00 or 11 in clause 22
        }
        if (framing) df |= DEC_F_FRAMING;
        dec_push(r, first, mid, phy | reg << 8 | op << 16, hf);
        dec_push(r, mid + 1, rise, shift & 0xFFFFU, df);
        bits = 0;
        idle = false;
    }
    if (bits) dec_push(r, first, n - 1, 0, DEC_F_ADDR | DEC_F_FRAMING);  // cut by the record's end
    return r->n;
}
