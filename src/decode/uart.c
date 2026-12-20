// UART: start-bit edge, bits by majority over the middle third of each bit, LSB first
#include "decode.h"

static uint32_t clampu(float x, uint32_t n) {
    if (x < 0) return 0;
    uint32_t v = (uint32_t)(x + 0.5f);
    return v < n ? v : n - 1;
}

// Level of bit k of a frame whose start edge is at t0
int uart_bit(const struct dig *d, float t0, float spb, int k) {
    float c = t0 + ((float)k + 0.5f) * spb, w = spb / 6;
    uint32_t a = clampu(c - w, d->n), b = clampu(c + w, d->n), ones = 0;
    for (uint32_t i = a; i <= b; i++) ones += (uint32_t)dig_at(d, i);
    uint32_t cnt = b - a + 1;
    if (2 * ones == cnt) return dig_at(d, clampu(c, d->n));
    return 2 * ones > cnt;
}

// True when FRAMES frames in a row from the start edge s end in valid stop bits, each next one at the first falling
// edge after the last one's stop bit: a start bit, not a data bit, began them
#define STREAM_FRAMES 4
static bool frames_hold(const struct dig *d, uint32_t s, float spb, int total, int stop) {
    for (int f = 0; f < STREAM_FRAMES; f++) {
        float t0 = (float)s - 0.5f;
        if (s >= d->n || t0 + (float)total * spb > (float)d->n) return f > 0;  // the record's end: as far as it goes
        if (uart_bit(d, t0, spb, 0) != 0) return false;
        for (int k = 0; k < stop; k++) {
            if (!uart_bit(d, t0, spb, total - stop + k)) return false;
        }
        s = dig_find(d, clampu(t0 + ((float)(total - stop) + 0.5f) * spb, d->n), 0);
    }
    return true;
}

// Where decoding starts: the end of the first idle (high) run at least a frame long, as a record that starts
// inside a frame otherwise syncs on a data bit (loopback, 2026-11-29). Without one (a stream sent back to back), the
// first falling edge within the first three frames from which several frames in a row hold (owner's CH341 at 9600,
// 2026-12-20: "95 95 21 11 4D" before the right bytes); failing that, the first high sample.
static uint32_t sync_point(const struct dig *d, float spb, int total, int stop) {
    float frame = (float)total * spb;
    uint32_t i = dig_find(d, 0, 1);
    while (i < d->n) {
        uint32_t lo = dig_find(d, i, 0);
        if ((float)(lo - i) >= frame && lo < d->n) return lo - 1;
        if (lo >= d->n) break;
        i = dig_find(d, lo, 1);
    }
    uint32_t limit = clampu(3 * frame, d->n);
    for (uint32_t s = dig_find(d, dig_find(d, 0, 1), 0); s < limit; s = dig_find(d, dig_find(d, s, 1), 0)) {
        if (frames_hold(d, s, spb, total, stop)) return s;
    }
    return dig_find(d, 0, 1);
}

int uart_decode(const struct dig *d, float spb, const struct uart_fmt *f, struct dec_result *r) {
    dec_reset(r);
    if (spb < UART_MIN_SPB || f->bits < 5 || f->bits > 8 || f->stop < 1 || f->stop > 2) return -1;
    int nbits = f->bits, npar = f->parity != UART_PARITY_NONE, total = 1 + nbits + npar + f->stop;
    uint32_t pos = sync_point(d, spb, total, f->stop);
    while (pos < d->n) {
        uint32_t s = dig_find(d, pos, 0);
        if (s >= d->n) break;
        float t0 = (float)s - 0.5f;  // the edge lies between the last high and the first low sample
        if (t0 + (float)total * spb > (float)d->n) break;  // frame cut off by the record's end
        if (uart_bit(d, t0, spb, 0) != 0) {  // glitch, not a start bit
            pos = dig_find(d, s, 1);
            continue;
        }
        unsigned v = 0, ones = 0;
        for (int k = 0; k < nbits; k++) {
            int b = uart_bit(d, t0, spb, 1 + k);
            v |= (unsigned)b << k;
            ones += (unsigned)b;
        }
        uint8_t flags = 0;
        if (npar) {
            ones += (unsigned)uart_bit(d, t0, spb, 1 + nbits);
            if ((ones & 1U) != (f->parity == UART_PARITY_ODD ? 1U : 0U)) flags |= DEC_F_PARITY;
        }
        for (int k = 0; k < f->stop; k++) {
            if (!uart_bit(d, t0, spb, 1 + nbits + npar + k)) flags |= DEC_F_FRAMING;
        }
        uint32_t end = clampu(t0 + (float)total * spb - 1, d->n);
        dec_push(r, s, end, (uint8_t)v, flags);
        // Next start bit: from the middle of the first stop bit; after a framing error, from the next high
        uint32_t mid_stop = clampu(t0 + ((float)(1 + nbits + npar) + 0.5f) * spb, d->n);
        pos = flags & DEC_F_FRAMING ? dig_find(d, mid_stop, 1) : mid_stop;
    }
    return r->n;
}

#define RUN_BINS 512U  // pulse lengths counted up to 511 samples; longer ones can't set the bit time

float uart_bit_samples(const struct dig *d) {
    uint8_t hist[RUN_BINS] = {0};  // saturating counts: plenty for an estimate, half the stack
    uint32_t total = 0, i = dig_find(d, 0, !dig_at(d, 0));  // skip the first, cut-off run
    while (i < d->n) {
        uint32_t j = dig_find(d, i, !dig_at(d, i));
        if (j >= d->n) break;  // the last run is cut off too
        uint32_t len = j - i;
        if (len < RUN_BINS) {
            if (hist[len] < 255) {
                hist[len]++;
                total++;
            }
        }
        i = j;
    }
    // Shortest length that at least 2 pulses (and 1/32 of all) have, within +50 %: a single glitch is skipped
    uint32_t need = total / 32 > 2 ? total / 32 : 2;
    for (uint32_t m = 1; m < RUN_BINS; m++) {
        if (!hist[m]) continue;
        uint32_t top = m + m / 2 + 1, cnt = 0, sum = 0;
        for (uint32_t l = m; l <= top && l < RUN_BINS; l++) {
            cnt += hist[l];
            sum += hist[l] * l;
        }
        if (cnt < need) continue;
        float p = (float)sum / (float)cnt;
        for (int pass = 0; pass < 2; pass++) {  // refine over pulses of 1-10 bits near whole multiples
            float ls = 0, ks = 0;
            for (uint32_t l = 1; l < RUN_BINS; l++) {
                if (!hist[l]) continue;
                float k = (float)(uint32_t)((float)l / p + 0.5f);
                if (k < 1 || k > 10 || (float)l < (k - 0.3f) * p || (float)l > (k + 0.3f) * p) continue;
                ls += (float)(hist[l] * l);
                ks += (float)hist[l] * k;
            }
            if (ks > 0) p = ls / ks;
        }
        return p;
    }
    return 0;
}

uint32_t uart_snap_baud(float baud) {
    static const uint32_t std[] = {300,    600,    1200,   2400,   4800,   9600,    14400,   19200,
                                   28800,  31250,  38400,  57600,  74880,  115200,  128000,  230400,
                                   250000, 460800, 500000, 921600, 1000000, 1500000, 2000000, 3000000};
    for (unsigned i = 0; i < sizeof std / sizeof std[0]; i++) {
        float q = baud / (float)std[i];
        if (q > 0.97f && q < 1.03f) return std[i];
    }
    return (uint32_t)(baud + 0.5f);
}
