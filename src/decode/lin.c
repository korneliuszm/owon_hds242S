// LIN 2.x: break, SYNC, protected ID, data, checksum (decode.h). A frame's bytes are gathered first, so its
// checksum can be told from data when the ID's length is unknown. Bytes before the record's first break are skipped.
#include "decode.h"

#define LIN_MAX 16U        // bytes kept per frame; a longer run up to the next break is dropped
#define LIN_IDLE_BITS 20U  // idle after the last byte that shows the response ended within the record

static uint32_t clampu(float x, uint32_t n) {
    if (x < 0) return 0;
    uint32_t v = (uint32_t)(x + 0.5f);
    return v < n ? v : n - 1;
}

uint8_t lin_pid(uint8_t id) {
    unsigned b = id & 0x3FU;
    unsigned p0 = (b ^ b >> 1 ^ b >> 2 ^ b >> 4) & 1U;
    unsigned p1 = ~(b >> 1 ^ b >> 3 ^ b >> 4 ^ b >> 5) & 1U;
    return (uint8_t)(b | p0 << 6 | p1 << 7);
}

static uint8_t checksum(const uint8_t *v, unsigned n, unsigned seed) {  // the inverted sum with carries added back
    unsigned s = seed;
    for (unsigned i = 0; i < n; i++) {
        s += v[i];
        if (s > 255U) s -= 255U;
    }
    return (uint8_t)~s;
}

struct lin_byte {
    uint32_t start, end;
    uint8_t v, flags;
};

// SYNC's bit time from its falling edges at bits 0, 2, 4, 6 and 8; 0 if the record ends first
static float sync_bit(const struct dig *d, uint32_t f0) {
    uint32_t f = f0;
    for (int k = 0; k < 4; k++) {
        f = dig_find(d, dig_find(d, f, 1), 0);
        if (f >= d->n) return 0;
    }
    return (float)(f - f0) / 8.0f;
}

// One frame's items: b[0] the PID, then the response; whole: not cut short by the record's end
static void emit(struct dec_result *r, const struct lin_byte *b, unsigned n, uint8_t err, const struct lin_cfg *c,
                 bool whole) {
    if (!n) return;
    uint8_t pid = b[0].v, id = pid & 0x3FU;
    bool pid_ok = lin_pid(id) == pid;
    dec_push(r, b[0].start, b[0].end, pid, (uint8_t)(b[0].flags | err | DEC_F_ADDR | (pid_ok ? 0U : DEC_F_PARITY)));
    unsigned m = n - 1, len = c->len[id], ck = 0;  // ck: the checksum's index in b, 0 for none
    if (pid_ok && len) ck = m > len ? len + 1 : 0;
    else if (pid_ok && whole && m >= 2 && m <= 9) ck = n - 1;
    uint8_t data[LIN_MAX];
    for (unsigned i = 1; i < n; i++) {
        uint8_t f = b[i].flags;
        if (ck && i > ck) f |= DEC_F_FRAMING;  // past the checksum
        if (!ck && len && pid_ok && whole && i == n - 1) f |= DEC_F_FRAMING;  // a response short of its length
        if (i == ck) {
            unsigned seed = !c->classic && id != 0x3C && id != 0x3D ? pid : 0U;
            if (checksum(data, ck - 1, seed) != b[i].v) f |= DEC_F_PARITY;
            f |= DEC_F_STOP;
        }
        data[i - 1] = b[i].v;
        dec_push(r, b[i].start, b[i].end, b[i].v, f);
    }
}

int lin_decode(const struct dig *d, float spb, const struct lin_cfg *c, struct dec_result *r) {
    dec_reset(r);
    if (spb < UART_MIN_SPB) return -1;
    uint32_t brk = (uint32_t)((float)LIN_BREAK_BITS * spb);
    uint32_t pos = dig_find(d, 0, 1);  // a record that starts low doesn't show where that low began
    while (pos < d->n) {
        uint32_t s = dig_find(d, pos, 0), e = dig_find(d, s, 1);
        if (e >= d->n) break;
        pos = e;
        if (e - s < brk) continue;
        uint32_t f0 = dig_find(d, e, 0);  // SYNC's start bit, after the delimiter
        float bit = f0 < d->n ? sync_bit(d, f0) : 0;
        if (bit <= 0) break;
        uint8_t err = 0;
        if (bit < spb * 0.85f || bit > spb * 1.15f) {
            bit = spb;
            err = DEC_F_FRAMING;
        }
        struct lin_byte b[LIN_MAX];
        unsigned n = 0;
        bool whole = false;
        uint32_t next = clampu((float)f0 - 0.5f + 9.5f * bit, d->n);  // the middle of SYNC's stop bit
        pos = d->n;
        while (n < LIN_MAX) {
            uint32_t bs = dig_find(d, next, 0);
            if (bs >= d->n) {
                whole = (float)(d->n - next) >= (float)LIN_IDLE_BITS * bit;
                break;
            }
            uint32_t be = dig_find(d, bs, 1);
            if (be - bs >= brk) {  // the next frame's break
                whole = true;
                pos = bs;
                break;
            }
            float t0 = (float)bs - 0.5f;
            if (t0 + 10.0f * bit > (float)d->n) break;
            if (uart_bit(d, t0, bit, 0)) {  // a glitch, not a start bit
                next = be;
                continue;
            }
            unsigned v = 0;
            for (int k = 0; k < 8; k++) v |= (unsigned)uart_bit(d, t0, bit, 1 + k) << k;
            uint8_t fl = uart_bit(d, t0, bit, 9) ? 0U : DEC_F_FRAMING;
            b[n++] = (struct lin_byte){bs, clampu(t0 + 10.0f * bit - 1.0f, d->n), (uint8_t)v, fl};
            uint32_t mid = clampu(t0 + 9.5f * bit, d->n);
            next = fl ? dig_find(d, mid, 1) : mid;
            pos = next;
        }
        emit(r, b, n, err, c, whole);
    }
    return r->n;
}
