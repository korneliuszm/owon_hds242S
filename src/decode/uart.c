// UART: start-bit edge, bits by majority over the middle third of each bit, LSB first
#include <stddef.h>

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

// Frames from pos to the record's end into r (NULL: only counted); returns the framing errors
static int run(const struct dig *d, uint32_t pos, float spb, const struct uart_fmt *f, struct dec_result *r, struct uart_trial_stats *stats) {
    int nbits = f->bits, npar = f->parity != UART_PARITY_NONE, total = 1 + nbits + npar + f->stop, errors = 0;
    while (pos < d->n) {
        uint32_t s = dig_find(d, pos, 0);
        if (s >= d->n) break;
        float t0 = (float)s - 0.5f;  // the edge lies between the last high and the first low sample
        if (t0 + (float)total * spb > (float)d->n) {  // frame cut off by the record's end
            if (stats) stats->cut++;
            break;
        }
        if (uart_bit(d, t0, spb, 0) != 0) {  // glitch, not a start bit
            pos = dig_find(d, s, 1);
            continue;
        }
        uint8_t flags = 0;
        for (int k = 0; k < f->stop; k++) {
            if (!uart_bit(d, t0, spb, 1 + nbits + npar + k)) flags |= DEC_F_FRAMING;
        }
        if (r || stats) {
            unsigned v = 0, ones = 0;
            for (int k = 0; k < nbits; k++) {
                int b = uart_bit(d, t0, spb, 1 + k);
                v |= (unsigned)b << k;
                ones += (unsigned)b;
            }
            if (npar) {
                ones += (unsigned)uart_bit(d, t0, spb, 1 + nbits);
                if ((ones & 1U) != (f->parity == UART_PARITY_ODD ? 1U : 0U)) flags |= DEC_F_PARITY;
            }
            if (stats) {
                if (stats->full < sizeof stats->bytes) stats->bytes[stats->full] = (uint8_t)v;
                stats->full++;
                stats->valid += !flags;
                stats->parity += !!(flags & DEC_F_PARITY);
                stats->framing += !!(flags & DEC_F_FRAMING);
                uint32_t end = clampu(t0 + (float)total * spb - 1, d->n);
                for (uint32_t j = s; j <= end; j = dig_find(d, j, !dig_at(d, j))) stats->edges++;
            }
            if (r) dec_push(r, s, clampu(t0 + (float)total * spb - 1, d->n), (uint8_t)v, flags);
        }
        errors += (flags & DEC_F_FRAMING) != 0;
        // Next start bit: from the middle of the first stop bit; after a framing error, from the next high
        uint32_t mid_stop = clampu(t0 + ((float)(1 + nbits + npar) + 0.5f) * spb, d->n);
        pos = flags & DEC_F_FRAMING ? dig_find(d, mid_stop, 1) : mid_stop;
    }
    return errors;
}

// Where decoding starts: the end of the first idle (high) run at least a frame long, as a record that starts
// inside a frame otherwise syncs on a data bit (loopback, 2026-11-29). Without one (a stream sent back to back), of
// the falling edges within the first three frames the one whose decode of the whole record has the fewest framing
// errors, the earliest on a tie (owner's CH341, 2026-12-20: "95 95 21 11 4D" before the right bytes; a false start
// held four or five frames in that text; in a simulation of 1000 records this left 0-1 % of back-to-back text records
// with a wrong byte, from 23 %, and no case worse); without an edge, the first high sample.
#define SYNC_CANDIDATES 32
static uint32_t sync_point(const struct dig *d, float spb, const struct uart_fmt *f) {
    float frame = (float)(1 + f->bits + (f->parity != UART_PARITY_NONE) + f->stop) * spb;
    uint32_t i = dig_find(d, 0, 1);
    while (i < d->n) {
        uint32_t lo = dig_find(d, i, 0);
        if ((float)(lo - i) >= frame && lo < d->n) return lo - 1;
        if (lo >= d->n) break;
        i = dig_find(d, lo, 1);
    }
    uint32_t limit = clampu(3 * frame, d->n), best = dig_find(d, 0, 1);
    int fewest = -1, tried = 0;
    for (uint32_t s = dig_find(d, best, 0); s < limit && tried < SYNC_CANDIDATES; s = dig_find(d, dig_find(d, s, 1), 0)) {
        int e = run(d, s, spb, f, NULL, NULL);
        tried++;
        if (fewest < 0 || e < fewest) {
            fewest = e;
            best = s;
        }
        if (e == 0) break;  // none can do better, and this is the earliest
    }
    return best;
}

int uart_decode(const struct dig *d, float spb, const struct uart_fmt *f, struct dec_result *r) {
    dec_reset(r);
    if (spb < UART_MIN_SPB || f->bits < 5 || f->bits > 8 || f->stop < 1 || f->stop > 2) return -1;
    run(d, sync_point(d, spb, f), spb, f, r, NULL);
    return r->n;
}

void uart_trial(const struct dig *d, float spb, const struct uart_fmt *f, struct uart_trial_stats *stats) {
    *stats = (struct uart_trial_stats){0};
    if (!d->n || d->n > UINT16_MAX || !(spb >= UART_MIN_SPB && spb <= d->n) ||
        f->bits < 5 || f->bits > 8 || f->stop < 1 || f->stop > 2) return;
    uint32_t pos = sync_point(d, spb, f);
    stats->cut = !dig_at(d, 0);
    run(d, pos, spb, f, NULL, stats);
}

#define RUN_BINS 512U  // pulse lengths counted up to 511 samples; longer ones can't set the bit time
#define RUN_BINS 512U  // pulse lengths counted up to 511 steps of 2^shift samples; longer ones can't set the bit time
// From this many samples bits too long for single steps are counted in eights
#define LONG_RECORD 8192U

static float bit_steps(const struct dig *d, unsigned shift) {
    uint8_t hist[RUN_BINS] = {0};  // saturating counts: plenty for an estimate, half the stack
    uint32_t total = 0, i = dig_find(d, 0, !dig_at(d, 0));  // skip the first, cut-off run
    while (i < d->n) {
        uint32_t j = dig_find(d, i, !dig_at(d, i));
        if (j >= d->n) break;  // the last run is cut off too
        uint32_t len = (j - i) >> shift;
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

float uart_bit_samples(const struct dig *d) {
    float p = bit_steps(d, 0);
    if (p > 0 || d->n < LONG_RECORD) return p;
    p = bit_steps(d, 3);
    return p > 0 ? (p + 0.5f) * 8.0f : 0;  // lengths were rounded down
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
