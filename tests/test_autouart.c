#include "autouart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int8_t samples[8000];
static struct au_work work;
static struct au_result out;
static unsigned n;
static void bit(int b, int inv, unsigned width) {
    assert(n + width <= sizeof samples);
    memset(samples + n, (b ^ inv) ? 48 : -32, width);
    n += width;
}
static void vector(unsigned baud, int bits, int par, int stop, int inv, unsigned width, bool deep) {
    n = 0;
    bit(1, inv, 13 * width + 3);
    for (unsigned i = 0; i < 24; i++) {
        unsigned v = (i * 173 + 37) & ((1U << bits) - 1);
        bit(0, inv, width);
        int p = par == UART_PARITY_ODD;
        for (int j = 0; j < bits; j++) {
            int b = (v >> j) & 1;
            bit(b, inv, width);
            p ^= b;
        }
        if (par) bit(p, inv, width);
        bit(1, inv, width * stop);
    }
    bit(1, inv, 2 * width);
    au_begin(&work, &out, samples, n, baud * width, deep);
    while (au_step(&work, &out)) {
    }
    for (unsigned i = 0; i < out.count; i++) {
        struct au_match *m = out.best + i;
        if (m->baud == baud && m->inv == inv && m->fmt.bits == bits && (int)m->fmt.parity == par &&
            m->fmt.stop == stop) {
            assert(m->stats.valid == 24 && m->stats.bytes[0] == (37 & ((1 << bits) - 1)));
            assert(m->measured >= baud * .99 && m->measured <= baud * 1.01);
            assert(i == 0 || out.multiple);
            return;
        }
    }
    fprintf(stderr, "missing %u %d%d%d inv%d count%u\n", baud, bits, par, stop, inv, out.count);
    assert(0);
}
int main(void) {
    vector(9600, 8, 0, 1, 0, 30, false);
    vector(115200, 8, 0, 1, 1, 16, false);
    vector(19200, 8, 2, 1, 0, 20, false);
    vector(38400, 8, 1, 1, 1, 20, false);
    vector(115200, 7, 2, 1, 0, 20, false);
    vector(115200, 8, 0, 2, 0, 20, false);
    vector(62500, 8, 0, 1, 0, 20, true);
    vector(74880, 5, 1, 2, 1, 20, true);
    // Inject a parity fault into the 4th frame and cut the final frame in half.
    vector(19200, 8, 2, 1, 0, 20, false);
    unsigned parity_bit = 13 * 20 + 3 + (3 * 11 + 9) * 20;
    for (unsigned i = parity_bit; i < parity_bit + 20; i++)
        samples[i] = samples[i] == 48 ? -32 : 48;
    au_begin(&work, &out, samples, n - 140, 384000, false);
    struct uart_trial_stats st;
    uart_trial(&(struct dig){work.bits[0], n - 140}, 20, &(struct uart_fmt){8, 2, 1}, &st);
    assert(st.full == 23 && st.valid == 22 && st.parity == 1 && !st.framing && st.cut == 1);

    // Repeated 55 with two stop bits also permits 8N1 with an idle bit.
    n = 0;
    bit(1, 0, 300);
    for (int i = 0; i < 24; i++) {
        for (int j = 0; j < 9; j++)
            bit(j % 2, 0, 20);
        bit(1, 0, 40);
    }
    bit(1, 0, 40);
    au_begin(&work, &out, samples, n, 192000, false);
    while (au_step(&work, &out)) {
    }
    assert(out.multiple);
    // A long idle and a single repeated symbol cannot establish a unique format.
    for (unsigned value = 0; value <= 255; value += 255) {
        n = 0;
        bit(1, 0, 1800);
        for (int i = 0; i < 24; i++) {
            bit(0, 0, 20);
            bit(value != 0, 0, 160);
            bit(1, 0, 40);
        }
        au_begin(&work, &out, samples, n, 192000, true);
        while (au_step(&work, &out)) {}
        assert(out.multiple);
    }
    // Sample phase 0.37, 0.5% baud drift over the burst, alternating +/-0.35 sample jitter.
    vector(115200, 8, 0, 1, 0, 20, false);
    int8_t original[8000];
    memcpy(original, samples, n);
    for (unsigned i = 0; i < n; i++) {
        float t = i + .37f + .0025f * i * i / n + (i % 2 ? .35f : -.35f);
        samples[i] = original[t < n ? (unsigned)t : n - 1];
    }
    samples[100] = -32; // one isolated glitch in the initial idle
    au_begin(&work, &out, samples, n, 2304000, false);
    while (au_step(&work, &out)) {}
    assert(out.count && out.best[0].baud == 115200 && out.best[0].stats.valid >= 23);
    // Four samples per bit and a single-sample spike.
    for (unsigned i = 0; i < 8000; i++)
        samples[i] = (i / 4) % 2 ? 48 : -32;
    samples[300] = 48;
    au_begin(&work, &out, samples, 8000, 38400, true);
    assert(!au_step(&work, &out) && !out.count);
    unsigned seed = 42;
    for (unsigned i = 0; i < 8000; i++) {
        seed = 1664525 * seed + 1013904223;
        samples[i] = (int)(seed >> 26) - 32;
    }
    au_begin(&work, &out, samples, 8000, 1000000, true);
    assert(!au_step(&work, &out) && !out.count);
    memset(samples, 0, sizeof samples);
    au_begin(&work, &out, samples, sizeof samples, 1000000, true);
    assert(!au_step(&work, &out) && !out.count);
    au_begin(&work, &out, NULL, 0, 0, false);
    assert(!au_step(&work, &out) && !out.count);
    printf("workspace %zu, result %zu\n", sizeof work, sizeof out);
}
