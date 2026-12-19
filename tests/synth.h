// Synthetic scope records for the decoder tests: logic levels drawn as signed 8-bit samples with
// linear (slow) edges, noise and an offset, like the deep read's counts (25 per division).
#ifndef SYNTH_H
#define SYNTH_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct synth {
    int8_t *s;
    uint32_t n;
    int low, high;    // counts
    float edge;       // samples per full edge (0: instant)
    int noise;        // peak noise, counts
    uint32_t seed;
    float t;          // current time in samples
    int level;        // current logic level
};

static uint32_t synth_rand(struct synth *y) {
    y->seed = y->seed * 1664525U + 1013904223U;
    return y->seed >> 8;
}

static int synth_clamp(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }

static void synth_init(struct synth *y, int8_t *s, uint32_t n, int low, int high, float edge, int noise) {
    memset(y, 0, sizeof *y);
    y->s = s;
    y->n = n;
    y->low = low;
    y->high = high;
    y->edge = edge;
    y->noise = noise;
    y->seed = 12345;
    y->level = 1;
}

// Holds `level` for dur samples (fractional), drawing the edge from the previous level at its start
static void synth_hold(struct synth *y, int level, float dur) {
    float t0 = y->t, t1 = y->t + dur;
    float from = (float)(y->level ? y->high : y->low), to = (float)(level ? y->high : y->low);
    uint32_t i0 = t0 < 0 ? 0 : (uint32_t)t0;
    if ((float)i0 < t0) i0++;  // ceil: t0 + 0.999999f rounds up past whole numbers in float
    for (uint32_t i = i0; i < y->n && (float)i < t1; i++) {
        float f = y->edge > 0 ? ((float)i - t0) / y->edge : 1.0f;
        if (f > 1) f = 1;
        float v = from + (to - from) * f;
        int nz = y->noise ? (int)(synth_rand(y) % (uint32_t)(2 * y->noise + 1)) - y->noise : 0;
        y->s[i] = (int8_t)synth_clamp((int)(v + (v >= 0 ? 0.5f : -0.5f)) + nz);
    }
    y->t = t1;
    y->level = level;
}

// One UART frame: start, data LSB first, optional parity (1 odd, 2 even), stop bits
static void synth_uart(struct synth *y, float spb, unsigned v, int bits, int parity, int stop) {
    synth_hold(y, 0, spb);
    unsigned ones = 0;
    for (int k = 0; k < bits; k++) {
        int b = (int)(v >> k & 1U);
        ones += (unsigned)b;
        synth_hold(y, b, spb);
    }
    if (parity) synth_hold(y, parity == 1 ? !(ones & 1U) : (int)(ones & 1U), spb);
    synth_hold(y, 1, spb * (float)stop);
}

struct synth_can_opt {
    bool ext, rtr, no_ack, bad_crc, no_stuff;
};

static uint16_t synth_crc15(const uint8_t *b, unsigned n) {
    uint16_t crc = 0;
    for (unsigned i = 0; i < n; i++) {
        int nxt = b[i] ^ (crc >> 14 & 1);
        crc = (uint16_t)(crc << 1 & 0x7FFF);
        if (nxt) crc ^= 0x4599;
    }
    return crc;
}

static void synth_put_bits(uint8_t *b, unsigned *n, uint32_t v, unsigned bits) {
    while (bits--) b[(*n)++] = (uint8_t)(v >> bits & 1U);
}

// A frame (dominant low), its stuff bits, CRC, ACK and EOF, then 3 bits of intermission
static void synth_can(struct synth *y, float bit, uint32_t id, const uint8_t *data, unsigned dlc, struct synth_can_opt o) {
    uint8_t b[160];
    unsigned n = 0;
    synth_put_bits(b, &n, 0, 1);
    if (o.ext) {
        synth_put_bits(b, &n, id >> 18, 11);
        synth_put_bits(b, &n, 3, 2);  // SRR, IDE
        synth_put_bits(b, &n, id & 0x3FFFFU, 18);
        synth_put_bits(b, &n, o.rtr, 1);
        synth_put_bits(b, &n, 0, 2);  // r1, r0
    } else {
        synth_put_bits(b, &n, id, 11);
        synth_put_bits(b, &n, o.rtr, 1);
        synth_put_bits(b, &n, 0, 2);  // IDE, r0
    }
    synth_put_bits(b, &n, dlc, 4);
    for (unsigned i = 0; !o.rtr && i < dlc; i++) synth_put_bits(b, &n, data[i], 8);
    uint16_t crc = synth_crc15(b, n);
    synth_put_bits(b, &n, crc ^ (o.bad_crc ? 1U : 0U), 15);
    unsigned run = 0;
    int last = -1;
    for (unsigned i = 0; i < n; i++) {
        synth_hold(y, b[i], bit);
        run = b[i] == last ? run + 1 : 1;
        last = b[i];
        if (run == 5 && !o.no_stuff) {
            synth_hold(y, !last, bit);
            last = !last;
            run = 1;
        }
    }
    synth_hold(y, 1, bit);              // CRC delimiter
    synth_hold(y, o.no_ack, bit);       // ACK slot
    synth_hold(y, 1, (1 + 7 + 3) * bit);  // ACK delimiter, EOF, intermission
}

struct synth_fd_opt {
    bool ext, brs, no_ack, bad_crc, bad_sbc;
};

static uint32_t synth_crc_step(uint32_t crc, int b, unsigned bits, uint32_t poly) {
    uint32_t top = 1UL << (bits - 1);
    int fb = ((crc & top) != 0) ^ b;
    crc = crc << 1 & ((top << 1) - 1U);
    return fb ? crc ^ poly : crc;
}

// A CAN FD frame: the data phase (with BRS) at dbit from BRS's sample point (both sample points 75 %) to the CRC
// delimiter's; dynamic stuffing through the data, then the stuff count and CRC-17/21 with fixed stuff bits
static void synth_can_fd(struct synth *y, float bit, float dbit, uint32_t id, const uint8_t *data, unsigned dlc,
                         struct synth_fd_opt o) {
    static const uint8_t len[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
    uint8_t b[600];
    unsigned n = 0, brs_at;
    synth_put_bits(b, &n, 0, 1);
    if (o.ext) {
        synth_put_bits(b, &n, id >> 18, 11);
        synth_put_bits(b, &n, 3, 2);  // SRR, IDE
        synth_put_bits(b, &n, id & 0x3FFFFU, 18);
        synth_put_bits(b, &n, 0, 1);  // RRS
    } else {
        synth_put_bits(b, &n, id, 11);
        synth_put_bits(b, &n, 0, 2);  // RRS, IDE
    }
    synth_put_bits(b, &n, 2, 2);  // FDF, res
    brs_at = n;
    synth_put_bits(b, &n, o.brs, 1);
    synth_put_bits(b, &n, 0, 1);  // ESI
    synth_put_bits(b, &n, dlc, 4);
    for (unsigned i = 0; i < len[dlc]; i++) synth_put_bits(b, &n, data[i], 8);
    bool wide = len[dlc] > 16;
    uint32_t crc = wide ? 1UL << 20 : 1UL << 16, poly = wide ? 0x102899UL : 0x1685BUL;
    unsigned cbits = wide ? 21 : 17, run = 0, stuffs = 0;
    int last = -1;
    bool data_phase = false;
    for (unsigned i = 0; i < n; i++) {  // the stuffed part, timed by phase
        float t = data_phase ? dbit : i == brs_at && o.brs ? 0.75f * bit + 0.25f * dbit : bit;
        synth_hold(y, b[i], t);
        crc = synth_crc_step(crc, b[i], cbits, poly);
        run = b[i] == last ? run + 1 : 1;
        last = b[i];
        if (i == brs_at && o.brs) data_phase = true;
        if (run == 5 && i + 1 < n) {
            synth_hold(y, !last, data_phase ? dbit : bit);
            last = !last;
            crc = synth_crc_step(crc, last, cbits, poly);
            run = 1;
            stuffs++;
        }
    }
    float db = o.brs ? dbit : bit;
    unsigned g = (stuffs & 7U) ^ (stuffs & 7U) >> 1, par = (g ^ g >> 1 ^ g >> 2) & 1U;
    unsigned sbc = (g << 1 | par) ^ (o.bad_sbc ? 2U : 0U);
    for (int s = 3; s >= 0; s--) crc = synth_crc_step(crc, (int)(sbc >> s & 1U), cbits, poly);
    uint32_t field = sbc << cbits | ((crc ^ (o.bad_crc ? 1U : 0U)) & ((1UL << cbits) - 1U));
    for (unsigned i = 0, total = 4 + cbits; i < total; i++) {
        if (i % 4 == 0) {  // a fixed stuff bit
            last = !last;
            synth_hold(y, last, db);
        }
        last = (int)(field >> (total - 1 - i) & 1U);
        synth_hold(y, last, db);
    }
    synth_hold(y, 1, o.brs ? 0.75f * dbit + 0.25f * bit : bit);  // CRC delimiter
    synth_hold(y, o.no_ack, bit);
    synth_hold(y, 1, (1 + 7 + 3) * bit);
}

// 1-Wire at standard speed, us samples per microsecond: a reset (and a presence pulse), or a byte of slots LSB first
static void synth_ow_reset(struct synth *y, float us, bool presence) {
    synth_hold(y, 0, 500 * us);
    synth_hold(y, 1, 30 * us);
    synth_hold(y, !presence, 120 * us);
    synth_hold(y, 1, 350 * us);
}

static void synth_ow_byte(struct synth *y, float us, unsigned v) {
    for (int i = 0; i < 8; i++) {
        int one = (int)(v >> i & 1U);
        synth_hold(y, 0, (one ? 6 : 62) * us);
        synth_hold(y, 1, (one ? 59 : 3) * us);
    }
}

// MDIO: one frame clocked on MDC (ya) and MDIO (yb), h samples a half period, after pre idle 1s; MDIO set at MDC's fall
static void synth_mdio(struct synth *ya, struct synth *yb, float h, unsigned pre, unsigned st, unsigned op, unsigned phy,
                       unsigned reg, unsigned ta, unsigned data) {
    uint64_t f = (uint64_t)((1ULL << pre) - 1U) << 32 | (uint64_t)st << 30 | (uint64_t)op << 28 | (uint64_t)phy << 23 |
                 (uint64_t)reg << 18 | (uint64_t)ta << 16 | data;
    for (int i = (int)pre + 31; i >= 0; i--) {
        synth_hold(ya, 0, h);
        synth_hold(yb, (int)(f >> i & 1U), h);
        synth_hold(ya, 1, h);
        synth_hold(yb, (int)(f >> i & 1U), h);
    }
}

// IR receiver output (low during a burst), us samples per microsecond: NEC (repeat: no bits), RC-5, RC-6
static void synth_nec(struct synth *y, float us, bool repeat, uint32_t bits32) {
    synth_hold(y, 0, 9000 * us);
    synth_hold(y, 1, (repeat ? 2250 : 4500) * us);
    for (int i = 0; !repeat && i < 32; i++) {
        synth_hold(y, 0, 560 * us);
        synth_hold(y, 1, (bits32 >> i & 1U ? 1690 : 565) * us);
    }
    synth_hold(y, 0, 560 * us);
    synth_hold(y, 1, 15000 * us);
}

static void synth_rc5(struct synth *y, float us, unsigned toggle, unsigned addr, unsigned cmd) {
    unsigned w = 1U << 13 | (cmd & 0x40U ? 0 : 1U << 12) | toggle << 11 | (addr & 31U) << 6 | (cmd & 63U);
    for (int i = 13; i >= 0; i--) {
        int one = (int)(w >> i & 1U);
        synth_hold(y, one, 889 * us);
        synth_hold(y, !one, 889 * us);
    }
    synth_hold(y, 1, 5000 * us);
}

static void synth_rc6(struct synth *y, float us, unsigned mode, unsigned toggle, uint32_t data, unsigned bits) {
    float t = 444.444f * us;
    synth_hold(y, 0, 6 * t);
    synth_hold(y, 1, 2 * t);
    unsigned head = 1U << 3 | (mode & 7U);
    for (int i = 3; i >= 0; i--) {
        int one = (int)(head >> i & 1U);
        synth_hold(y, !one, t);
        synth_hold(y, one, t);
    }
    synth_hold(y, !toggle, 2 * t);
    synth_hold(y, (int)toggle, 2 * t);
    for (int i = (int)bits - 1; i >= 0; i--) {
        int one = (int)(data >> i & 1U);
        synth_hold(y, !one, t);
        synth_hold(y, one, t);
    }
    synth_hold(y, 1, 5000 * us);
}

// WS2812 bits MSB first at spus samples per microsecond (a 1 high 0.8 us, a 0 high 0.4 us; 1.25 us a bit)
static void synth_ws2812(struct synth *y, float spus, uint32_t v, int bits) {
    for (int i = bits - 1; i >= 0; i--) {
        bool one = v >> i & 1U;
        synth_hold(y, 1, (one ? 0.8f : 0.4f) * spus);
        synth_hold(y, 0, (one ? 0.45f : 0.85f) * spus);
    }
}

#endif
