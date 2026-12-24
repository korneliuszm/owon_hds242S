// CAN (ISO 11898-1) and CAN FD: bits sampled at the sample point and resynchronised on every edge, destuffed from SOF
// through the data, CRC-15 (Classical) or the stuff count and CRC-17/21 (FD, the data phase at its own rate) checked
#include <stddef.h>

#include "decode.h"

#define CAN_IDLE_BITS 7U  // recessive bits before a SOF: EOF's length, more than a frame's stuffing allows

struct can_rd {
    const struct dig *d;
    float spb, sp;  // the phase's: nominal, or the data phase's after BRS
    float te;       // the last edge resynchronised to (between samples)
    float pos;      // the last sample point
    uint32_t k;     // bits since te
    uint32_t prev;  // the last sample read
    float at;       // the last bit's start
    unsigned run;   // equal bits in a row, for destuffing
    int last;       // the last bit on the line (stuff bits included)
    bool stuff, crc_on, err, end;
    uint8_t stuffs;  // dynamic stuff bits, for FD's stuff count
    uint16_t crc;    // CRC-15 over the destuffed bits
    uint32_t c17, c21;  // FD's, over every bit, stuff bits too
};

// The next bit on the line: a resync to any edge since the last sample, then a sample at the sample point
static int raw_bit(struct can_rd *q) {
    const struct dig *d = q->d;
    float pos = q->te + ((float)q->k + q->sp) * q->spb;
    uint32_t e = dig_find(d, q->prev + 1, !dig_at(d, q->prev));
    if ((float)e < pos) {
        q->te = (float)e - 0.5f;
        q->k = 0;
        pos = q->te + q->sp * q->spb;
    }
    if (pos >= (float)d->n - 1.0f) {
        q->end = true;
        return 1;
    }
    q->pos = pos;
    q->prev = (uint32_t)(pos + 0.5f);
    q->at = pos - q->sp * q->spb;
    q->k++;
    return dig_at(d, q->prev);
}

// From the last sample point on at another rate: its bit starts (1 - sp) of a bit later (ISO 11898-1 bit rate switch)
static void switch_rate(struct can_rd *q, float spb, float sp) {
    q->te = q->pos + (1.0f - sp) * spb;
    q->k = 0;
    q->spb = spb, q->sp = sp;
}

static uint32_t crc_step(uint32_t crc, int b, unsigned bits, uint32_t poly) {
    uint32_t top = 1UL << (bits - 1);
    int fb = ((crc & top) != 0) ^ b;
    crc = crc << 1 & ((top << 1) - 1U);
    return fb ? crc ^ poly : crc;
}

static void fd_crcs(struct can_rd *q, int b) {
    q->c17 = crc_step(q->c17, b, 17, 0x1685BUL);
    q->c21 = crc_step(q->c21, b, 21, 0x102899UL);
}

// A bit of the frame: stuff bits taken out (a sixth equal bit is a stuff error), the CRCs run over it
static int bit(struct can_rd *q) {
    for (;;) {
        int b = raw_bit(q);
        if (q->end) return 1;
        if (q->stuff && q->run == 5) {
            if (b == q->last) {
                q->err = true;
                return b;
            }
            q->run = 1;
            q->last = b;
            q->stuffs++;
            fd_crcs(q, b);
            continue;
        }
        if (q->stuff) {
            q->run = b == q->last ? q->run + 1 : 1;
            q->last = b;
            fd_crcs(q, b);
        }
        if (q->crc_on) q->crc = (uint16_t)crc_step(q->crc, b, 15, 0x4599U);
        return b;
    }
}

static uint32_t can_field(struct can_rd *q, unsigned n, uint32_t *first) {  // n bits MSB first
    uint32_t v = 0;
    for (unsigned i = 0; i < n && !q->err && !q->end; i++) {
        v = v << 1 | (uint32_t)bit(q);
        if (i == 0 && first) *first = (uint32_t)(q->at + 0.5f);
    }
    return v;
}

// FD's stuff count and CRC: a fixed stuff bit, the other value than the bit before, ahead of every four bits
static uint32_t fixed_field(struct can_rd *q, unsigned n, unsigned *done, uint32_t *first) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n && !q->err && !q->end; i++, (*done)++) {
        if (*done % 4 == 0 && raw_bit(q) == q->last) q->err = true;
        int b = raw_bit(q);
        if (i == 0 && first) *first = (uint32_t)(q->at + 0.5f);
        q->last = b;
        v = v << 1 | (uint32_t)b;
    }
    return v;
}

static uint32_t here(const struct can_rd *q) {  // the last bit's end sample
    float e = q->at + q->spb - 1.0f;
    return e < (float)q->d->n - 1.0f ? (uint32_t)(e + 0.5f) : q->d->n - 1;
}

// The SOF at or after `from`: the first falling edge after CAN_IDLE_BITS of recessive
static uint32_t find_sof(const struct dig *d, uint32_t from, float spb) {
    uint32_t h = dig_find(d, from, 1);
    while (h < d->n) {
        uint32_t l = dig_find(d, h, 0);
        if (l >= d->n) break;
        if ((float)(l - h) >= (float)CAN_IDLE_BITS * spb) return l;
        h = dig_find(d, l, 1);
    }
    return d->n;
}

static unsigned fd_len(unsigned dlc) {
    static const uint8_t len[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
    return len[dlc & 15U];
}

// ACK slot and delimiter; FD tolerates a second delimiter bit and a second ACK bit (the phase shift of the switch back)
static int ack(struct can_rd *q, bool fd, int *delim) {
    int a = raw_bit(q), b = raw_bit(q);
    if (!fd || (a == 0 && b == 1)) {
        *delim = b;
        return !a;
    }
    if (a == 0) {  // a second ACK bit
        *delim = raw_bit(q);
        return 1;
    }
    if (b == 1) {  // nobody acknowledged
        *delim = b;
        return 0;
    }
    int c = raw_bit(q);  // a second CRC delimiter bit, then the ACK (one or two bits)
    *delim = c ? c : raw_bit(q);
    return 1;
}

// One frame from its SOF; returns where to look for the next
static uint32_t frame(const struct dig *d, uint32_t sof, const struct can_cfg *c, struct dec_result *r) {
    struct can_rd q = {.d = d, .spb = c->spb, .sp = c->sp, .te = (float)sof - 0.5f, .prev = sof - 1, .last = -1,
                       .stuff = true, .crc_on = true, .c17 = 1UL << 16, .c21 = 1UL << 20};
    uint32_t start = sof;
    bit(&q);  // SOF
    uint32_t id = can_field(&q, 11, NULL);
    int rtr = bit(&q), ide = bit(&q), fdf, brs = 0;
    if (ide) {
        id = id << 18 | can_field(&q, 18, NULL);
        rtr = bit(&q);
    }
    fdf = bit(&q);  // r1 (extended) or r0 in Classical CAN, FDF in FD
    bool bad = false;
    if (ide || fdf) bad = bit(&q) && fdf;  // r0, or FD's res (dominant)
    if (fdf) {
        brs = bit(&q);
        if (brs && !q.err && !q.end) {
            if (c->dspb < CAN_MIN_SPB) bad = true;  // too few samples a data bit: not read
            else switch_rate(&q, c->dspb, c->dsp);
        }
        if (!bad) bit(&q);  // ESI
    }
    uint32_t dlc = bad ? 0 : can_field(&q, 4, NULL);
    if (q.end) return d->n;
    unsigned f = DEC_F_ADDR | (ide ? DEC_F_EXT : 0U) | (rtr && !fdf ? DEC_F_READ : 0U) | (fdf ? DEC_F_FD : 0U) |
                 (brs ? DEC_F_BRS : 0U) | dlc << DEC_F_DLC_SHIFT;
    if (q.err || bad) {  // a stuff error, a recessive res or a data phase too fast: the rest isn't read
        dec_push(r, start, here(&q), id, f | DEC_F_FRAMING);
        return here(&q);
    }
    dec_push(r, start, here(&q), id, f);
    unsigned n = fdf ? fd_len(dlc) : rtr ? 0 : dlc > 8 ? 8 : dlc;
    for (unsigned i = 0; i < n; i++) {
        uint32_t first = 0, v = can_field(&q, 8, &first);
        if (q.end) return d->n;
        dec_push(r, first, here(&q), v, q.err ? DEC_F_FRAMING : 0U);
        if (q.err) return here(&q);
    }
    uint32_t first = 0, crc;
    bool wrong;
    if (fdf) {  // the stuff count (Gray code and parity) and the CRC, both after fixed stuff bits
        q.stuff = false;
        unsigned done = 0;
        uint32_t sbc = fixed_field(&q, 4, &done, &first);
        for (int s = 3; s >= 0; s--) fd_crcs(&q, (int)(sbc >> s & 1U));
        uint32_t want = n > 16 ? q.c21 : q.c17;
        crc = fixed_field(&q, n > 16 ? 21 : 17, &done, NULL);
        unsigned g = sbc >> 1, b = g ^ g >> 1 ^ g >> 2;  // Gray to binary
        wrong = crc != want || (b & 7U) != (q.stuffs & 7U) || (sbc & 1U) != ((g ^ g >> 1 ^ g >> 2) & 1U);
    } else {
        uint16_t want = q.crc;
        q.crc_on = false;
        crc = can_field(&q, 15, &first);
        if (!q.err && !q.end && q.run == 5 && raw_bit(&q) == q.last) q.err = true;  // the stuff bit after the CRC's last
        wrong = crc != want;
    }
    if (q.end) return d->n;
    int delim = raw_bit(&q), ack_delim;
    if (fdf && brs) switch_rate(&q, c->spb, c->sp);  // back at the CRC delimiter's sample point
    int acked = ack(&q, fdf, &ack_delim);
    if (q.end) return d->n;
    unsigned cf = DEC_F_STOP | (fdf ? DEC_F_FD : 0U) | (wrong ? DEC_F_PARITY : 0U) | (acked ? DEC_F_ACK : 0U);
    if (q.err || !delim || !ack_delim) cf |= DEC_F_FRAMING;
    uint32_t end = here(&q);
    dec_push(r, first, end, crc, cf);
    if (!(cf & (DEC_F_FRAMING | DEC_F_PARITY))) {
        int eof = 1;
        for (unsigned i = 0; i < 7; i++) eof &= raw_bit(&q);
        r->good += eof && !q.end;
    }
    return end;
}

int can_decode(const struct dig *d, const struct can_cfg *c, struct dec_result *r) {
    dec_reset(r);
    if (c->spb < CAN_MIN_SPB || c->sp < 0.1f || c->sp > 0.9f || c->dsp < 0.1f || c->dsp > 0.9f) return -1;
    uint32_t s = find_sof(d, 0, c->spb);
    while (s < d->n) s = find_sof(d, frame(d, s, c, r), c->spb);
    return r->n;
}

uint32_t can_snap_rate(float rate) {
    static const uint32_t std[] = {10000, 20000, 33333, 50000, 62500, 83333, 100000, 125000, 250000, 500000, 800000, 1000000};
    for (unsigned i = 0; i < sizeof std / sizeof std[0]; i++) {
        float q = rate / (float)std[i];
        if (q > 0.97f && q < 1.03f) return std[i];
    }
    return (uint32_t)(rate + 0.5f);
}
