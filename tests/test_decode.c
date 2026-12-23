// Host test of src/decode/: thresholding, UART (set and detected baud), I2C, SPI and the screen mapping, on
// synthetic records with noise and slow edges. Prints the samples-per-bit limits it finds.
#include <stdio.h>
#include <string.h>

#include "decode/decode.h"
#include "synth.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

#define N 8000U
static int8_t raw[N], raw2[N];
static uint8_t bits[(N + 7) / 8], bits2[(N + 7) / 8];
static struct dec_item items[200];
static struct dec_result res = {items, 200, 0, false, 0, 0, 0, 0};

static struct dig to_dig(const int8_t *s, uint8_t *b, bool invert) {
    struct dig_level lv;
    dig_levels(s, N, &lv);
    dig_threshold(s, N, &lv, invert, b);
    return (struct dig){b, N};
}

static const struct uart_fmt F8N1 = {8, UART_PARITY_NONE, 1};

// "Hello, UART" plus all-ones/zeros bytes, after idle; returns the byte count written
static const uint8_t msg[] = "Hello, UART\x00\xFF\x55\xAA";
#define MSG_LEN (sizeof msg - 1)

static void make_uart(float spb, float edge, int noise, const struct uart_fmt *f, unsigned count) {
    struct synth y;
    synth_init(&y, raw, N, -40, 40, edge, noise);
    synth_hold(&y, 1, 37.3f);
    for (unsigned i = 0; i < count; i++) {
        int par = f->parity == UART_PARITY_ODD ? 1 : f->parity == UART_PARITY_EVEN ? 2 : 0;
        synth_uart(&y, spb, msg[i % MSG_LEN] & ((1U << f->bits) - 1), f->bits, par, f->stop);
    }
    synth_hold(&y, 1, (float)N);
}

// Frames that fit the record, all right and in order
static bool uart_ok(float spb, const struct uart_fmt *f, unsigned count) {
    if (res.n == 0) return false;
    for (unsigned i = 0; i < res.n; i++) {
        if (res.item[i].flags || res.item[i].value != (msg[i % MSG_LEN] & ((1U << f->bits) - 1))) return false;
    }
    unsigned frame = 1U + f->bits + (f->parity ? 1U : 0U) + f->stop;
    unsigned fit = (unsigned)((N - 38) / (spb * (float)frame)), want = count < fit ? count : fit;
    return res.n == (int)want || (want == fit && res.n + 1 == (int)want);  // the last may touch the record's end
}

static void test_levels(void) {
    struct dig_level lv;
    memset(raw, 5, N);
    CHECK(!dig_levels(raw, N, &lv));  // flat: no signal
    make_uart(10, 0, 0, &F8N1, 4);
    CHECK(dig_levels(raw, N, &lv));
    CHECK(lv.low == -40 && lv.high == 40 && lv.lo == -10 && lv.hi == 10);
    raw[100] = 127;  // one spike is dropped as an outlier
    raw[200] = -128;
    CHECK(dig_levels(raw, N, &lv) && lv.high == 40 && lv.low == -40);
    for (int inv = 0; inv < 2; inv++) {  // in place, as decode_scpi.c's second channel: the same bits
        make_uart(3, 0.4f, 6, &F8N1, 200);
        dig_levels(raw, N, &lv);
        dig_threshold(raw, N, &lv, inv, bits);
        dig_threshold(raw, N, &lv, inv, (uint8_t *)raw);
        CHECK(!memcmp(bits, raw, sizeof bits));
    }
}

static void test_uart_basic(void) {
    make_uart(10, 0, 0, &F8N1, 20);
    struct dig d = to_dig(raw, bits, false);
    CHECK(uart_decode(&d, 10, &F8N1, &res) == 20);
    CHECK(uart_ok(10, &F8N1, 20));
    CHECK(res.item[0].start == 38 && res.item[0].end == 37 + 100);  // edge at 37.3: first low sample 38
    CHECK(uart_decode(&d, 3, &F8N1, &res) < 0);                       // below UART_MIN_SPB

    // Inverted line (idle low)
    for (unsigned i = 0; i < N; i++) raw[i] = (int8_t)-raw[i];
    d = to_dig(raw, bits, true);
    CHECK(uart_decode(&d, 10, &F8N1, &res) == 20 && uart_ok(10, &F8N1, 20));

    // 8E1 and 7N1, 8O2
    static const struct uart_fmt f8e1 = {8, UART_PARITY_EVEN, 1}, f7n1 = {7, UART_PARITY_NONE, 1},
                                 f8o2 = {8, UART_PARITY_ODD, 2};
    make_uart(9, 2, 4, &f8e1, 30);
    d = to_dig(raw, bits, false);
    uart_decode(&d, 9, &f8e1, &res);
    CHECK(uart_ok(9, &f8e1, 30));
    uart_decode(&d, 9, &(struct uart_fmt){8, UART_PARITY_ODD, 1}, &res);  // wrong parity: every byte flagged
    CHECK(res.n == 30 && (res.item[3].flags & DEC_F_PARITY));
    make_uart(9, 2, 4, &f7n1, 30);
    d = to_dig(raw, bits, false);
    uart_decode(&d, 9, &f7n1, &res);
    CHECK(uart_ok(9, &f7n1, 30));
    make_uart(9, 2, 4, &f8o2, 30);
    d = to_dig(raw, bits, false);
    uart_decode(&d, 9, &f8o2, &res);
    CHECK(uart_ok(9, &f8o2, 30));

    // Stop bit held low (a break): framing error, then decoding resumes
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 0, 0);
    synth_hold(&y, 1, 50);
    synth_uart(&y, 10, 'A', 8, 0, 1);
    synth_hold(&y, 0, 200);
    synth_hold(&y, 1, 30);
    synth_uart(&y, 10, 'B', 8, 0, 1);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    uart_decode(&d, 10, &F8N1, &res);
    CHECK(res.n == 3 && res.item[0].value == 'A' && res.item[1].value == 0 &&
          (res.item[1].flags & DEC_F_FRAMING) && res.item[2].value == 'B' && !res.item[2].flags);
}

// A stream sent back to back (no idle a frame long) that the record cuts at any point: decoding syncs on a real start
// bit, so every byte shown is right and consecutive (owner's CH341, 2026-12-20: "95 95 21 11 4D" before "0123")
static void test_uart_stream_cut(void) {
    static const uint8_t txt[] = "FreeHDS 0123\r\n";
    static int8_t big[2 * N];
    const unsigned len = sizeof txt - 1;
    const float spb = 10.4f;  // 9600 baud at 100 kS/s
    int bad = 0;
    for (unsigned cut = 0; cut < 200; cut += 7) {
        struct synth y;
        synth_init(&y, big, 2 * N, -40, 40, 0, 0);
        for (unsigned i = 0; i < 2 * N / 80; i++) synth_uart(&y, spb, txt[i % len], 8, 0, 1);
        memcpy(raw, big + 300 + cut, N);
        struct dig d = to_dig(raw, bits, false);
        uart_decode(&d, spb, &F8N1, &res);
        bool ok = false;
        for (unsigned k = 0; k < len && !ok; k++) {  // the first byte shown may be any of the text's
            ok = res.n > 50;
            for (unsigned i = 0; ok && i < res.n; i++) ok = !res.item[i].flags && res.item[i].value == txt[(k + i) % len];
        }
        bad += !ok;
    }
    CHECK(bad == 0);
}

// Smallest samples per bit (in 0.5 steps) that decodes every frame, set baud or detected
static float min_spb(float edge_frac, int noise, bool detect) {
    for (float spb = 2.0f; spb <= 16.0f; spb += 0.5f) {
        make_uart(spb, edge_frac * spb, noise, &F8N1, 400);
        struct dig d = to_dig(raw, bits, false);
        float use = spb;
        if (detect) {
            float p = uart_bit_samples(&d);
            if (p <= 0) continue;
            use = p;
        }
        if (use < UART_MIN_SPB) continue;
        if (uart_decode(&d, use, &F8N1, &res) > 0 && uart_ok(spb, &F8N1, 400)) return spb;
    }
    return 99;
}

static void test_uart_limits(void) {
    float clean = min_spb(0, 0, false), slow = min_spb(0.4f, 6, false);
    float aclean = min_spb(0, 0, true), aslow = min_spb(0.4f, 6, true);
    printf("UART min samples per bit: set baud %.1f clean, %.1f slow edges + noise; detected %.1f, %.1f\n",
           (double)clean, (double)slow, (double)aclean, (double)aslow);
    CHECK(clean <= 4.0f && slow <= 4.0f);
    CHECK(aclean <= 5.0f && aslow <= 6.0f);

    // Every spb from 4 up decodes with a set baud, also off-grid ones
    for (float spb = 4.0f; spb < 60.0f; spb += 0.37f) {
        make_uart(spb, 0.3f * spb, 6, &F8N1, 400);
        struct dig d = to_dig(raw, bits, false);
        uart_decode(&d, spb, &F8N1, &res);
        CHECK(uart_ok(spb, &F8N1, 400));
        if (!uart_ok(spb, &F8N1, 400)) {
            unsigned bad = 0;
            while (bad < res.n && !res.item[bad].flags && res.item[bad].value == msg[bad % MSG_LEN]) bad++;
            printf("  spb %.2f: %u frames, first bad %u (%02X flags %X)\n", (double)spb, res.n, bad,
                   bad < res.n ? res.item[bad].value : 0, bad < res.n ? res.item[bad].flags : 0);
        }
    }
    // A 2 % baud error still decodes (10 bits: 0.2 bit of drift by the stop bit)
    make_uart(10.2f, 3, 6, &F8N1, 400);
    struct dig d = to_dig(raw, bits, false);
    uart_decode(&d, 10, &F8N1, &res);
    CHECK(uart_ok(10.2f, &F8N1, 400));
}

static void test_autobaud(void) {
    // 9600 baud at 500 kS/s (1 ms/div): 52.08 samples per bit; 115200 at 2.5 MS/s (200 us/div): 21.7
    static const struct {
        float rate;
        uint32_t baud;
    } cases[] = {{500000, 9600}, {2500000, 115200}, {2500000, 9600}, {25000000, 1000000}, {500000, 19200}};
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        float spb = cases[i].rate / (float)cases[i].baud;
        make_uart(spb, 0.3f * spb, 6, &F8N1, 400);
        struct dig d = to_dig(raw, bits, false);
        float p = uart_bit_samples(&d);
        uint32_t b = uart_snap_baud(cases[i].rate / p);
        CHECK(b == cases[i].baud);
        if (b != cases[i].baud) printf("  autobaud %u at %.0f: got %u (%.2f spb)\n", cases[i].baud,
                                       (double)cases[i].rate, b, (double)p);
    }
    CHECK(uart_snap_baud(9500) == 9600 && uart_snap_baud(9000) == 9000 && uart_snap_baud(117000) == 115200);
    // A single 1-sample glitch in the idle line doesn't set the bit time
    make_uart(20, 4, 0, &F8N1, 50);
    raw[20] = -40;
    struct dig d = to_dig(raw, bits, false);
    float p = uart_bit_samples(&d);
    CHECK(p > 19.5f && p < 20.5f);
}

// --- I2C -----------------------------------------------------------------------------------------------

static struct synth ya, yb;  // SDA, SCL

static void both(int sda, int scl, float dur) {
    synth_hold(&ya, sda, dur);
    synth_hold(&yb, scl, dur);
}

static void i2c_byte(float q, unsigned v, int ack) {  // q: quarter of an SCL period
    for (int k = 7; k >= -1; k--) {
        int b = k >= 0 ? (int)(v >> k & 1U) : !ack;
        both(b, 0, q);
        both(b, 1, 2 * q);
        both(b, 0, q);
    }
}

static void i2c_start(float q) {
    both(1, 1, q);
    both(0, 1, q);
    both(0, 0, q);
}

static void i2c_stop(float q) {
    both(0, 0, q);
    both(0, 1, q);
    both(1, 1, q);
}

static void make_i2c(float q, float edge, int noise) {
    synth_init(&ya, raw, N, -50, 50, edge, noise);
    synth_init(&yb, raw2, N, -50, 50, edge, noise);
    ya.seed = 777;
    both(1, 1, 20);
    i2c_start(q);  // write 0x12, 0x34 to 0x50, then read one byte with a repeated START
    i2c_byte(q, 0x50 << 1, 1);
    i2c_byte(q, 0x12, 1);
    i2c_byte(q, 0x34, 1);
    both(1, 0, q);
    i2c_start(q);
    i2c_byte(q, 0x50 << 1 | 1, 1);
    i2c_byte(q, 0xC3, 0);
    i2c_stop(q);
    both(1, 1, N);
}

static bool i2c_ok(void) {
    static const struct {
        uint8_t v, f;
    } want[] = {
        {0xA0, DEC_F_START | DEC_F_ADDR | DEC_F_ACK},
        {0x12, DEC_F_ACK},
        {0x34, DEC_F_ACK},
        {0xA1, DEC_F_START | DEC_F_ADDR | DEC_F_READ | DEC_F_ACK},
        {0xC3, DEC_F_STOP},
    };
    if (res.n != 5) return false;
    for (unsigned i = 0; i < 5; i++) {
        if (res.item[i].value != want[i].v || res.item[i].flags != want[i].f) return false;
    }
    return true;
}

static void test_i2c(void) {
    make_i2c(10, 3, 5);
    struct dig sda = to_dig(raw, bits, false), scl = to_dig(raw2, bits2, false);
    CHECK(i2c_decode(&sda, &scl, &res) == 5 && i2c_ok());
    for (unsigned i = 0; !i2c_ok() && i < res.n; i++) {
        printf("  i2c %u: %u-%u %02X %02X\n", i, res.item[i].start, res.item[i].end, res.item[i].value,
               res.item[i].flags);
    }
    CHECK(res.item[0].start < res.item[0].end && res.item[1].start > res.item[0].end);
    float qmin = 99;
    for (float q = 0.5f; q <= 8; q += 0.25f) {
        make_i2c(q, q / 2, 4);
        sda = to_dig(raw, bits, false);
        scl = to_dig(raw2, bits2, false);
        i2c_decode(&sda, &scl, &res);
        if (i2c_ok()) {
            qmin = q;
            break;
        }
    }
    printf("I2C min samples per SCL period: %.1f (slow edges + noise)\n", (double)(4 * qmin));
    CHECK(qmin <= 1.0f);
    // Cut short by a STOP after 4 bits: a flagged partial byte
    synth_init(&ya, raw, N, -50, 50, 0, 0);
    synth_init(&yb, raw2, N, -50, 50, 0, 0);
    both(1, 1, 20);
    i2c_start(5);
    for (int k = 0; k < 4; k++) {
        both(1, 0, 5);
        both(1, 1, 10);
        both(1, 0, 5);
    }
    i2c_stop(5);
    both(1, 1, N);
    sda = to_dig(raw, bits, false);
    scl = to_dig(raw2, bits2, false);
    CHECK(i2c_decode(&sda, &scl, &res) == 1 && (res.item[0].flags & DEC_F_FRAMING) && res.item[0].value == 0xF0);
}

// --- SPI -----------------------------------------------------------------------------------------------

static const uint8_t spi_msg[] = {0x9F, 0x00, 0xFF, 0x5A, 0x01, 0x80};

// Clock on raw (CLK), data on raw2; half: samples per half clock period; gaps between words
static void make_spi(int mode, bool lsb, float half, float gap, float edge, int noise, unsigned bits_last) {
    int cpol = mode >> 1, cpha = mode & 1;
    synth_init(&ya, raw, N, -45, 45, edge, noise);
    synth_init(&yb, raw2, N, -45, 45, edge, noise);
    ya.level = cpol;
    yb.seed = 99;
    both(cpol, 0, 30);  // ya = clock, yb = data here
    for (unsigned w = 0; w < sizeof spi_msg; w++) {
        unsigned nb = w + 1 == sizeof spi_msg ? bits_last : 8;
        for (unsigned k = 0; k < nb; k++) {
            int b = (int)(spi_msg[w] >> (lsb ? k : 7 - k) & 1U);
            // Data changes at the bit's start; CPHA 0 samples on the leading edge mid-bit, CPHA 1 on the trailing
            both(cpha ? !cpol : cpol, b, half);
            both(cpha ? cpol : !cpol, b, half);
        }
        both(cpol, 0, gap > 0 ? gap : 0);
    }
    both(cpol, 0, N);
}

static void test_spi(void) {
    for (int mode = 0; mode < 4; mode++) {
        for (int lsb = 0; lsb < 2; lsb++) {
            make_spi(mode, lsb, 4, 40, 1, 4, 8);
            struct dig clk = to_dig(raw, bits, false), dat = to_dig(raw2, bits2, false);
            struct spi_cfg c = {(uint8_t)mode, lsb != 0, 8};
            spi_decode(&clk, &dat, &c, &res);
            bool ok = res.n == sizeof spi_msg;
            for (unsigned i = 0; ok && i < res.n; i++) ok = res.item[i].value == spi_msg[i] && !res.item[i].flags;
            CHECK(ok);
            if (!ok) printf("  SPI mode %d lsb %d: %u words\n", mode, lsb, res.n);
        }
    }
    // Back-to-back words (no gap), 2 samples per half period
    make_spi(0, false, 2, 0, 0.5f, 3, 8);
    struct dig clk = to_dig(raw, bits, false), dat = to_dig(raw2, bits2, false);
    spi_decode(&clk, &dat, &(struct spi_cfg){0, false, 8}, &res);
    CHECK(res.n == sizeof spi_msg && res.item[3].value == 0x5A);
    // Last word cut at 5 bits: flagged
    make_spi(0, false, 4, 40, 1, 0, 5);
    clk = to_dig(raw, bits, false);
    dat = to_dig(raw2, bits2, false);
    spi_decode(&clk, &dat, &(struct spi_cfg){0, false, 8}, &res);
    CHECK(res.n == sizeof spi_msg && (res.item[5].flags & DEC_F_FRAMING) && res.item[5].value == 0x80);
    CHECK(spi_decode(&clk, &dat, &(struct spi_cfg){4, false, 8}, &res) < 0);
}

// --- LIN -----------------------------------------------------------------------------------------------

static uint8_t lin_sum(const uint8_t *v, unsigned n, unsigned seed) {
    unsigned s = seed;
    for (unsigned i = 0; i < n; i++) {
        s += v[i];
        if (s > 255U) s -= 255U;
    }
    return (uint8_t)~s;
}

enum { CK_ENH, CK_CLASSIC, CK_WRONG, CK_NONE };

// Break (13 bits), delimiter, SYNC, PID (bad_parity flips bit 6), data, checksum, all at the frame's own bit time
static void lin_frame(struct synth *y, float bit, uint8_t id, const uint8_t *data, unsigned n, int ck, bool bad_parity) {
    synth_hold(y, 0, 13 * bit);
    synth_hold(y, 1, bit);
    synth_uart(y, bit, 0x55, 8, 0, 1);
    uint8_t pid = (uint8_t)(lin_pid(id) ^ (bad_parity ? 0x40U : 0U));
    synth_uart(y, bit, pid, 8, 0, 1);
    for (unsigned i = 0; i < n; i++) synth_uart(y, bit, data[i], 8, 0, 1);
    uint8_t c = lin_sum(data, n, ck == CK_ENH || ck == CK_WRONG ? pid : 0U);
    if (ck != CK_NONE) synth_uart(y, bit, ck == CK_WRONG ? (uint8_t)(c ^ 1U) : c, 8, 0, 1);
    synth_hold(y, 1, 2 * bit);
}

#define LIN_ITEM(i, v, f) (res.item[i].value == (v) && res.item[i].flags == (f))

static void test_lin(void) {
    CHECK(lin_pid(0x00) == 0x80 && lin_pid(0x01) == 0xC1 && lin_pid(0x3C) == 0x3C && lin_pid(0x3D) == 0x7D);
    static const uint8_t hi[] = {0x48, 0x69}, eight[] = {1, 2, 3, 4, 5, 6, 7, 8};
    struct lin_cfg c = {.len = {[0x3C] = 8, [0x3D] = 8}};
    struct synth y;

    // Lengths unknown: enhanced and classic checksums, a wrong one, the diagnostic ID's classic, a header alone
    synth_init(&y, raw, N, -40, 40, 2, 2);
    synth_hold(&y, 1, 100);
    lin_frame(&y, 10, 0x12, hi, 2, CK_ENH, false);
    lin_frame(&y, 10, 0x21, hi, 2, CK_WRONG, false);
    lin_frame(&y, 10, 0x3C, eight, 8, CK_CLASSIC, false);
    lin_frame(&y, 10, 0x05, NULL, 0, CK_NONE, false);  // no responder
    lin_frame(&y, 10, 0x13, hi, 1, CK_ENH, true);  // ID parity wrong: nothing checked
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    CHECK(lin_decode(&d, 10, &c, &res) == 4 + 4 + 10 + 1 + 3);
    uint8_t p12 = lin_pid(0x12), p21 = lin_pid(0x21);
    CHECK(LIN_ITEM(0, p12, DEC_F_ADDR) && LIN_ITEM(1, 0x48, 0) && LIN_ITEM(2, 0x69, 0));
    CHECK(LIN_ITEM(3, lin_sum(hi, 2, p12), DEC_F_STOP));
    CHECK(LIN_ITEM(4, p21, DEC_F_ADDR) && LIN_ITEM(7, lin_sum(hi, 2, p21) ^ 1U, DEC_F_STOP | DEC_F_PARITY));
    CHECK(LIN_ITEM(8, 0x3C, DEC_F_ADDR) && LIN_ITEM(16, 8, 0) && LIN_ITEM(17, lin_sum(eight, 8, 0), DEC_F_STOP));
    CHECK(LIN_ITEM(18, lin_pid(0x05), DEC_F_ADDR));
    CHECK(LIN_ITEM(19, lin_pid(0x13) ^ 0x40U, DEC_F_ADDR | DEC_F_PARITY) && LIN_ITEM(20, 0x48, 0) && res.item[21].flags == 0);
    CHECK(res.item[0].start >= 100 + 24 * 10 && res.item[0].end - res.item[0].start >= 98);  // after break and SYNC

    c.classic = true;  // the enhanced sum read as classic: wrong; the diagnostic frame still right
    lin_decode(&d, 10, &c, &res);
    CHECK(res.item[3].flags == (DEC_F_STOP | DEC_F_PARITY) && res.item[17].flags == DEC_F_STOP);
    c.classic = false;

    // Known lengths: 2 bytes for 0x12 (and its checksum), a response one short
    c.len[0x12] = 2;
    synth_init(&y, raw, N, -40, 40, 2, 2);
    synth_hold(&y, 1, 100);
    lin_frame(&y, 10, 0x12, hi, 2, CK_ENH, false);
    lin_frame(&y, 10, 0x12, hi, 1, CK_NONE, false);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    CHECK(lin_decode(&d, 10, &c, &res) == 6);
    CHECK(res.item[3].flags == DEC_F_STOP && res.item[5].flags == DEC_F_FRAMING);
    c.len[0x12] = 0;

    // SYNC sets the bit time: 10 % off the nominal decodes; 25 % off is flagged on the ID
    synth_init(&y, raw, N, -40, 40, 2, 2);
    synth_hold(&y, 1, 100);
    lin_frame(&y, 11, 0x12, hi, 2, CK_ENH, false);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    CHECK(lin_decode(&d, 10, &c, &res) == 4 && LIN_ITEM(3, lin_sum(hi, 2, p12), DEC_F_STOP));
    lin_decode(&d, 8, &c, &res);
    CHECK(res.n > 0 && res.item[0].flags & DEC_F_FRAMING);

    // Cut by the record's end: the last byte isn't taken for a checksum
    synth_init(&y, raw, N, -40, 40, 2, 2);
    synth_hold(&y, 1, (float)N - 10 * (14 + 10 + 10 + 20 + 3));
    lin_frame(&y, 10, 0x12, hi, 2, CK_ENH, false);
    d = to_dig(raw, bits, false);
    lin_decode(&d, 10, &c, &res);
    CHECK(res.n == 3 && res.item[2].flags == 0);
}

// --- CAN -----------------------------------------------------------------------------------------------

#define CAN_ITEM(i, v, f) (res.item[i].value == (v) && res.item[i].flags == (f))
#define CAN_ID(dlc) (DEC_F_ADDR | (dlc) << DEC_F_DLC_SHIFT)

// --- Modbus RTU --------------------------------------------------------------------------------------

// A frame at 10 samples a bit, 8E1 (11 bits a character), its CRC appended low byte first unless bad
static void mb_frame(struct synth *y, const uint8_t *b, unsigned n, bool bad, unsigned gap_after) {
    uint16_t crc = 0xFFFF;
    for (unsigned i = 0; i < n; i++) {
        synth_uart(y, 10, b[i], 8, 2, 1);
        crc = modbus_crc(crc, b[i]);
        if (i == gap_after) synth_hold(y, 1, 200);  // 2 characters of silence inside the frame
    }
    if (bad) crc ^= 0x100;
    synth_uart(y, 10, crc & 0xFF, 8, 2, 1);
    synth_uart(y, 10, crc >> 8, 8, 2, 1);
}

static void test_modbus(void) {
    static const uint8_t rd[] = {0x11, 0x03, 0x00, 0x6B, 0x00, 0x03}, ex[] = {0x11, 0x83, 0x02};
    CHECK(modbus_crc(modbus_crc(modbus_crc(modbus_crc(modbus_crc(modbus_crc(0xFFFF, 0x11), 3), 0), 0x6B), 0), 3) == 0x8776);
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 1.5f, 2);
    synth_hold(&y, 1, 60);  // the end of a frame begun before the record
    synth_uart(&y, 10, 0x55, 8, 2, 1);
    synth_uart(&y, 10, 0xAA, 8, 2, 1);
    synth_hold(&y, 1, 400);
    mb_frame(&y, rd, 6, false, 99);
    synth_hold(&y, 1, 400);
    mb_frame(&y, rd, 6, true, 99);
    synth_hold(&y, 1, 400);
    mb_frame(&y, rd, 6, false, 2);
    synth_hold(&y, 1, 400);
    mb_frame(&y, ex, 3, false, 99);  // an exception reply
    synth_hold(&y, 1, 400);
    for (unsigned i = 0; y.t < (float)N; i++) synth_uart(&y, 10, rd[i % 6], 8, 2, 1);  // cut by the record's end
    struct dig d = to_dig(raw, bits, false);
    static const struct uart_fmt f8e1 = {8, UART_PARITY_EVEN, 1};
    uart_decode(&d, 10, &f8e1, &res);
    unsigned bytes = res.n;
    modbus_frames(&res, N, 10, &f8e1, 9600, 0.5f);
    CHECK(res.n + 4U == bytes && res.n > 25);  // each CRC one item (uart_decode skips the fragment: no idle before)
    CHECK(res.item[0].value == 0x11 && res.item[0].flags == DEC_F_ADDR);
    CHECK(res.item[1].value == 0x03 && res.item[1].flags == DEC_F_CMD);
    CHECK(res.item[5].value == 0x03 && res.item[6].value == 0x8776 && res.item[6].flags == DEC_F_STOP);
    CHECK(res.item[13].flags == (DEC_F_STOP | DEC_F_PARITY));
    CHECK(res.item[17].flags == DEC_F_GAP && res.item[20].flags == DEC_F_STOP);  // byte 3 after the silence
    CHECK(res.item[22].value == 0x83 && res.item[22].flags == DEC_F_CMD && res.item[24].flags == DEC_F_STOP);
    CHECK(res.item[25].flags == DEC_F_ADDR && res.item[30].value == 0x03 && !(res.item[res.n - 1].flags & DEC_F_STOP));
}

// --- 1-Wire --------------------------------------------------------------------------------------------

static void test_onewire(void) {
    // A DS18B20's ROM code (family 28h, serial, CRC), read with Read ROM; then an unanswered reset and Skip ROM
    static const uint8_t rom[8] = {0x28, 0xFF, 0x4C, 0x58, 0x91, 0x16, 0x04, 0x00};
    uint8_t code[8];
    memcpy(code, rom, 8);
    uint8_t crc = 0;
    for (int i = 0; i < 7; i++) crc = onewire_crc(crc, code[i]);
    code[7] = crc;
    CHECK(onewire_crc(0, 0x02) == 0xBC);  // Maxim AN27's table: 02h -> BCh
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 0.5f, 2);
    synth_hold(&y, 1, 30);
    synth_ow_byte(&y, 1, 0xA5);  // slots before the first reset: skipped
    synth_hold(&y, 1, 100);
    synth_ow_reset(&y, 1, true);
    synth_ow_byte(&y, 1, 0x33);
    for (int i = 0; i < 8; i++) synth_ow_byte(&y, 1, code[i]);
    synth_ow_reset(&y, 1, false);
    synth_ow_byte(&y, 1, 0xCC);
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    CHECK(onewire_decode(&d, 1, &res) == 1 + 9 + 1 + 1);
    CHECK(res.item[0].flags == (DEC_F_START | DEC_F_ACK) && res.item[1].value == 0x33 && res.item[1].flags == DEC_F_CMD);
    CHECK(res.item[2].value == 0x28 && res.item[8].value == 0x04 && res.item[9].value == crc);
    CHECK(res.item[9].flags == DEC_F_STOP);
    CHECK(res.item[10].flags == DEC_F_START && res.item[11].value == 0xCC && res.item[11].flags == DEC_F_CMD);
    CHECK(onewire_decode(&d, 0.2f, &res) < 0);  // 15 us are 3 samples

    // A ROM code with a wrong CRC
    code[7] ^= 1;
    synth_init(&y, raw, N, -40, 40, 0.5f, 2);
    synth_hold(&y, 1, 30);
    synth_ow_reset(&y, 1, true);
    synth_ow_byte(&y, 1, 0x55);
    for (int i = 0; i < 8; i++) synth_ow_byte(&y, 1, code[i]);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    CHECK(onewire_decode(&d, 1, &res) == 10 && res.item[9].flags == (DEC_F_STOP | DEC_F_PARITY));

    // A reset with presence that finds the item array full: no other item takes its presence flag
    synth_init(&y, raw, N, -40, 40, 0.5f, 2);
    synth_hold(&y, 1, 30);
    synth_ow_reset(&y, 1, true);
    synth_ow_byte(&y, 1, 0xCC);
    synth_ow_reset(&y, 1, true);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    struct dec_item two[2];
    struct dec_result small = {two, 2, 0, false, 0, 0, 0, 0};
    CHECK(onewire_decode(&d, 1, &small) == 2 && small.overflow);
    CHECK(two[0].flags == (DEC_F_START | DEC_F_ACK) && two[1].value == 0xCC && two[1].flags == DEC_F_CMD);
}

// --- IR remote -----------------------------------------------------------------------------------------

static uint32_t nec_bits(unsigned addr, unsigned cmd) { return addr | (~addr & 0xFFU) << 8 | cmd << 16 | (~cmd & 0xFFU) << 24; }

static void test_ir(void) {
    const float us = 0.05f;  // 50 kSa/s: a 560 us burst is 28 samples
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 1, 2);
    synth_hold(&y, 1, 100);
    synth_hold(&y, 0, 560 * us);  // a stray burst: skipped
    synth_hold(&y, 1, 3000 * us);
    synth_nec(&y, us, false, nec_bits(0x00, 0x45));
    synth_nec(&y, us, true, 0);
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    CHECK(ir_decode(&d, us, &res) == 3);
    CHECK(res.item[0].flags == DEC_F_START && res.item[0].value == (IR_NEC | 32U << 16));
    CHECK(res.item[1].flags == DEC_F_STOP && res.item[1].value == nec_bits(0x00, 0x45));
    CHECK(res.item[2].flags == DEC_F_START && res.item[2].value == IR_REPEAT);
    CHECK(ir_decode(&d, 0.005f, &res) < 0);  // 560 us are 2.8 samples

    // A 16-bit address with a failed command check, then a leader the record cuts
    synth_init(&y, raw, N, -40, 40, 1, 2);
    synth_hold(&y, 1, 100);
    synth_nec(&y, us, false, 0x34U | 0x12U << 8 | 0x45U << 16);
    synth_hold(&y, 0, N);
    d = to_dig(raw, bits, false);
    CHECK(ir_decode(&d, us, &res) == 3);
    CHECK(res.item[1].flags == (DEC_F_STOP | DEC_F_PARITY | DEC_F_EXT));
    CHECK(res.item[2].flags == (DEC_F_START | DEC_F_FRAMING) && res.item[2].end == N - 1);

    // At 40 kSa/s: a NEC frame cut short, then RC-5 (toggle, then command bit 6 from S2) and RC-6 (mode 0, then mode 6 with 32 bits)
    const float u4 = 0.04f;
    synth_init(&y, raw, N, -40, 40, 1, 2);
    synth_hold(&y, 1, 100);
    synth_hold(&y, 0, 9000 * u4);
    synth_hold(&y, 1, 4500 * u4);
    for (int i = 0; i < 12; i++) {  // 12 bits of 0xAFF5: F5, then F of 4 bits
        synth_hold(&y, 0, 560 * u4);
        synth_hold(&y, 1, (0xAFF5U >> i & 1U ? 1690 : 565) * u4);
    }
    synth_hold(&y, 0, 560 * u4);
    synth_hold(&y, 1, 5000 * u4);
    synth_rc5(&y, u4, 1, 0x05, 0x35);
    synth_rc5(&y, u4, 0, 0x1F, 0x75);
    synth_rc6(&y, u4, 0, 1, 0x000C, 16);
    synth_rc6(&y, u4, 6, 0, 0x800F0416U, 32);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    CHECK(ir_decode(&d, u4, &res) == 10);
    CHECK(res.item[1].flags == (DEC_F_STOP | DEC_F_FRAMING | 1U << IR_KIND_SHIFT | 1U << IR_BYTES_SHIFT));
    CHECK(res.item[1].value == 0xF50F0000U);  // bytes as received, the first at the top, left-aligned
    CHECK(res.item[2].value == (IR_RC5 | 1U << 8 | 14U << 16) && res.item[3].value == (0x05U << 8 | 0x35U));
    CHECK(res.item[3].flags == (DEC_F_STOP | IR_RC5 << IR_KIND_SHIFT));
    CHECK(res.item[5].value == (0x1FU << 8 | 0x75U) && res.item[5].flags & DEC_F_EXT);
    CHECK(res.item[6].value == (IR_RC6 | 1U << 8 | 16U << 16) && res.item[7].value == 0x000C);
    CHECK(res.item[8].value == (IR_RC6 | 6U << 12 | 32U << 16) && res.item[9].value == 0x800F0416U);
    CHECK(res.item[9].flags == (DEC_F_STOP | DEC_F_EXT | IR_RC6 << IR_KIND_SHIFT | 3U << IR_BYTES_SHIFT));

    // RC-6 mode 6 with one data bit, its units after the leader at 0.8 (accepted: 0.75-1.25): the frame ends before
    // the nominal 12 units of header, and the items still run forwards. Burst and space alternate, in units:
    // start 1, mode 110, trailer 0 (no toggle), data 0, so no run is 3 units (2.4 would read as 2)
    const float us2 = 0.2f, t = 444.444f * us2, s = 0.8f * t;
    synth_init(&y, raw, N, -40, 40, 1, 2);
    synth_hold(&y, 1, 2000);
    synth_hold(&y, 0, 6 * t);
    synth_hold(&y, 1, 2 * t);
    static const int len[] = {1, 1, 1, 1, 1, 2, 1, 2, 2, 1, 1};
    for (int i = 0; i < 11; i++) synth_hold(&y, i & 1, (float)len[i] * s);
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    CHECK(ir_decode(&d, us2, &res) == 2);
    CHECK(res.item[0].value == (IR_RC6 | 6U << 12 | 1U << 16) && res.item[1].value == 0);
    CHECK(res.item[0].start <= res.item[0].end && res.item[0].end < res.item[1].start &&
          res.item[1].start <= res.item[1].end);
}

// --- WS2812 --------------------------------------------------------------------------------------------

static void test_ws2812(void) {
    const float spus = 20;  // 20 MSa/s
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 0, 0);
    synth_hold(&y, 0, 100);
    synth_ws2812(&y, spus, 0x15, 5);  // before the first reset: skipped
    synth_hold(&y, 0, 60 * spus);
    synth_ws2812(&y, spus, 0xFF0000, 24);
    synth_ws2812(&y, spus, 0x00FF00, 24);
    synth_ws2812(&y, spus, 0x0000FF, 24);
    synth_ws2812(&y, spus, 0x2A5, 10);  // a LED cut short by the reset
    synth_hold(&y, 0, 60 * spus);
    synth_ws2812(&y, spus, 0x123456, 24);
    synth_hold(&y, 1, 0.58f * spus);  // 12 samples, between the codes: read as a 1, marked
    synth_hold(&y, 0, 0.67f * spus);
    synth_ws2812(&y, spus, 0, 23);
    synth_hold(&y, 0, N);
    struct dig d = to_dig(raw, bits, false);
    CHECK(ws2812_decode(&d, spus, &res) == 6);
    CHECK(res.item[0].value == (0xFF0000U | 1U << 24) && res.item[0].flags == 0);
    CHECK(res.item[1].value == (0x00FF00U | 2U << 24) && res.item[2].value == (0x0000FFU | 3U << 24));
    CHECK(res.item[3].value == (0x2A5U << 14 | 4U << 24) && res.item[3].flags == DEC_F_FRAMING);
    CHECK(res.item[4].value == (0x123456U | 1U << 24) && res.item[4].flags == 0);
    CHECK(res.item[5].value == (0x800000U | 2U << 24) && res.item[5].flags == DEC_F_PARITY);
    CHECK(res.item[1].start == res.item[0].end + 1);  // back to back: a LED ends at the next one's first rise
    CHECK(ws2812_decode(&d, 4, &res) < 0);           // 0.4 us are 1.6 samples
}

// --- MDIO ----------------------------------------------------------------------------------------------

static void test_mdio(void) {
    struct synth ya, yb;
    synth_init(&ya, raw, N, -40, 40, 0.5f, 2);
    synth_init(&yb, raw2, N, -40, 40, 0.5f, 2);
    synth_hold(&ya, 1, 20);
    synth_hold(&yb, 0, 20);
    synth_mdio(&ya, &yb, 5, 0, 0, 0, 0, 0, 0, 0);  // zeros before an idle 1: inside something, skipped
    synth_mdio(&ya, &yb, 5, 32, 1, 2, 0x0C, 0x01, 0, 0x7849);  // a read of PHY 0Ch's BMSR, answered
    synth_mdio(&ya, &yb, 5, 1, 1, 1, 0x0C, 0x00, 2, 0x1200);  // a write, one idle bit before it
    synth_mdio(&ya, &yb, 5, 1, 1, 2, 0x03, 0x02, 3, 0xFFFF);  // a read no PHY answered
    synth_mdio(&ya, &yb, 5, 1, 0, 3, 0x01, 0x03, 0, 0x0000);  // clause 45: read at PRTAD 1, DEVAD 3
    synth_mdio(&ya, &yb, 5, 1, 1, 1, 0x00, 0x00, 1, 0x0000);  // a write with a bad turnaround
    synth_hold(&ya, 1, 100);
    synth_hold(&yb, 1, 100);
    synth_mdio(&ya, &yb, 5, 1, 1, 2, 0x00, 0x00, 0, 0x0000);  // cut by the record's end
    struct dig mdc = to_dig(raw, bits, false), mdio = to_dig(raw2, bits2, false);
    mdc.n = mdio.n = (uint32_t)ya.t - 200;
    CHECK(mdio_decode(&mdc, &mdio, &res) == 11);
    CHECK(res.item[0].value == (0x0CU | 0x01U << 8 | 2U << 16) && res.item[0].flags == (DEC_F_ADDR | DEC_F_READ));
    CHECK(res.item[1].value == 0x7849 && res.item[1].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(res.item[2].value == (0x0CU | 1U << 16) && res.item[2].flags == DEC_F_ADDR);
    CHECK(res.item[3].value == 0x1200 && res.item[3].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(res.item[5].value == 0xFFFF && res.item[5].flags == DEC_F_STOP);
    CHECK(res.item[6].flags == (DEC_F_ADDR | DEC_F_READ | DEC_F_EXT) && (res.item[6].value & 0xFFFF) == 0x0301);
    CHECK(res.item[9].flags == (DEC_F_STOP | DEC_F_ACK | DEC_F_FRAMING));
    CHECK(res.item[10].flags == (DEC_F_ADDR | DEC_F_FRAMING));
    CHECK(res.item[0].start < res.item[1].start && res.item[1].end < res.item[2].start);
    // Slow MDC edges (4 samples: high is seen 2.5 after the edge's start) and a fast PHY, which changes MDIO at 2.7: the
    // first high sample often has the next bit, the one before it never. Half periods of 10.3 walk through the phases
    synth_init(&ya, raw, N, -40, 40, 4, 2);
    synth_init(&yb, raw2, N, -40, 40, 0, 2);
    synth_hold(&ya, 1, 20 + 10.3f - 2.7f);
    synth_hold(&yb, 1, 20);  // each bit then holds from 2.7 after a rising edge to 2.7 after the next
    synth_mdio(&ya, &yb, 10.3f, 32, 1, 2, 0x0C, 0x01, 0, 0x5A35);
    synth_mdio(&ya, &yb, 10.3f, 1, 1, 2, 0x15, 0x0A, 0, 0xA5CA);
    synth_hold(&ya, 1, N);
    synth_hold(&yb, 1, N);
    mdc = to_dig(raw, bits, false), mdio = to_dig(raw2, bits2, false);
    CHECK(mdio_decode(&mdc, &mdio, &res) == 4);
    CHECK(res.item[0].value == (0x0CU | 0x01U << 8 | 2U << 16) && res.item[0].flags == (DEC_F_ADDR | DEC_F_READ));
    CHECK(res.item[1].value == 0x5A35 && res.item[1].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(res.item[2].value == (0x15U | 0x0AU << 8 | 2U << 16) && res.item[2].flags == (DEC_F_ADDR | DEC_F_READ));
    CHECK(res.item[3].value == 0xA5CA && res.item[3].flags == (DEC_F_STOP | DEC_F_ACK));

    // The record begins within the idle bit before a frame, S samples before its rising edge: at 1 the bit is read from
    // sample 0; at 0 the clock begins high and that bit is gone, so the frame has no idle 1 before it
    for (int s = 0; s <= 5; s++) {
        synth_init(&ya, raw, N, -40, 40, 0, 0);
        synth_init(&yb, raw2, N, -40, 40, 0, 0);
        ya.t = yb.t = (float)(s - 5);
        synth_mdio(&ya, &yb, 5, 1, 1, 1, 0x0C, 0x00, 2, 0x1234);
        synth_hold(&ya, 1, N);
        synth_hold(&yb, 1, N);
        mdc = to_dig(raw, bits, false), mdio = to_dig(raw2, bits2, false);
        int n = mdio_decode(&mdc, &mdio, &res);
        CHECK(dig_at(&mdc, 0) == (s == 0));
        if (s) CHECK(n == 2 && res.item[0].value == (0x0CU | 1U << 16) && res.item[1].value == 0x1234);
        else CHECK(n < 2 || res.item[1].value != 0x1234);
    }
    for (int k = 0; k < 2; k++) {  // the shortest half periods read, MDIO set at MDC's fall
        const float h = k ? 2.5f : 2.0f;
        synth_init(&ya, raw, N, -40, 40, 0, 2);
        synth_init(&yb, raw2, N, -40, 40, 0, 2);
        synth_mdio(&ya, &yb, h, 32, 1, 1, 0x0C, 0x00, 2, 0xA5CA);
        synth_hold(&ya, 1, N);
        synth_hold(&yb, 1, N);
        mdc = to_dig(raw, bits, false), mdio = to_dig(raw2, bits2, false);
        CHECK(mdio_decode(&mdc, &mdio, &res) == 2 && res.item[1].value == 0xA5CA);
    }
    mdc.n = mdio.n = 200;  // a half period of 1 sample
    synth_init(&ya, raw, N, -40, 40, 0, 0);
    for (int i = 0; i < 50; i++) {
        synth_hold(&ya, 0, 1);
        synth_hold(&ya, 1, 1);
    }
    mdc = to_dig(raw, bits, false);
    mdc.n = 200;
    CHECK(mdio_decode(&mdc, &mdio, &res) < 0);
}

// CRC-21 of a BRS frame with an 11-bit ID, by long division, sharing nothing with synth.h's and can.c's shift registers:
// the frame's bits with their stuff bits, the stuff count and 21 zeros, divided by ISO 11898-1's generator
static uint32_t crc21_divided(uint32_t id, unsigned dlc, const uint8_t *data, unsigned len) {
    static const uint8_t powers[] = {21, 20, 13, 11, 7, 4, 3, 0};  // x^21 + x^20 + x^13 + x^11 + x^7 + x^4 + x^3 + 1
    static uint8_t plain[22 + 8 * 64], m[2 * sizeof plain];
    unsigned np = 0, n = 0, stuffs = 0;
    plain[np++] = 0;  // SOF
    for (int i = 10; i >= 0; i--) plain[np++] = id >> i & 1U;
    static const uint8_t control[] = {0, 0, 1, 0, 1, 0};  // RRS, IDE, FDF, res, BRS, ESI
    for (unsigned i = 0; i < sizeof control; i++) plain[np++] = control[i];
    for (int i = 3; i >= 0; i--) plain[np++] = dlc >> i & 1U;
    for (unsigned i = 0; i < 8 * len; i++) plain[np++] = data[i / 8] >> (7 - i % 8) & 1U;
    for (unsigned i = 0; i < np; i++) {
        m[n++] = plain[i];
        bool five = n >= 5;  // equal on the line, stuff bits counted; none after the last bit: a fixed one follows
        for (unsigned k = 2; five && k <= 5; k++) five = m[n - k] == m[n - 1];
        if (five && i + 1 < np) m[n] = !m[n - 1], n++, stuffs++;
    }
    static const uint8_t gray[8] = {0, 1, 3, 2, 6, 7, 5, 4}, parity[8] = {0, 1, 0, 1, 0, 1, 0, 1};  // of the Gray code
    for (int i = 2; i >= 0; i--) m[n++] = gray[stuffs % 8] >> i & 1U;
    m[n++] = parity[stuffs % 8];
    for (unsigned i = 0; i < 21; i++) m[n + i] = 0;
    m[0] ^= 1U;  // the register starts at 1 << 20
    for (unsigned i = 0; i < n; i++) {
        if (!m[i]) continue;
        for (unsigned k = 0; k < sizeof powers; k++) m[i + 21 - powers[k]] ^= 1U;
    }
    uint32_t rest = 0;
    for (unsigned i = 0; i < 21; i++) rest = rest << 1 | m[n + i];
    return rest;
}

// Frames over 16 bytes: their CRC-21 against the division, a wrong one, and a wrong stuff count under a right CRC-21
static void test_can_crc21(void) {
    static uint8_t mixed[64], zeros[64];
    for (unsigned i = 0; i < sizeof mixed; i++) mixed[i] = (uint8_t)(i * 37 + 1);
    static const struct { unsigned dlc, len; } size[] = {{11, 20}, {13, 32}, {15, 64}};
    const struct can_cfg fd = {20, 0.75f, 5, 0.75f};
    const unsigned ok = DEC_F_STOP | DEC_F_FD | DEC_F_ACK;
    for (unsigned k = 0; k < 6; k++) {
        const unsigned dlc = size[k / 2].dlc, len = size[k / 2].len, id = 0x123U + 0x111U * k;
        const uint8_t *data = k & 1U ? zeros : mixed;
        const uint32_t want = crc21_divided(id, dlc, data, len);
        for (unsigned bad = 0; bad < 3; bad++) {
            struct synth y;
            synth_init(&y, raw, N, -40, 40, 1.0f, 2);
            synth_hold(&y, 1, 200);
            synth_can_fd(&y, 20, 5, id, data, dlc,
                         (struct synth_fd_opt){.brs = true, .bad_crc = bad == 1, .bad_sbc = bad == 2});
            synth_hold(&y, 1, N);
            struct dig d = to_dig(raw, bits, false);
            CHECK(can_decode(&d, &fd, &res) == (int)len + 2);
            const struct dec_item *crc = &res.item[len + 1];
            CHECK(res.item[0].value == id && res.item[len].value == data[len - 1] && res.item[len].flags == 0);
            CHECK(crc->flags == (bad ? ok | DEC_F_PARITY : ok));
            if (bad < 2) CHECK(crc->value == (want ^ bad));  // synth.h's wrong CRC: its last bit
            else CHECK(crc->value != want);                 // the CRC covers the wrong count, and is right for it
        }
    }
}

static void test_can(void) {
    static const uint8_t hi[] = {0x48, 0x69}, runs[] = {0x00, 0xFF, 0x00, 0xFF, 0x0F, 0xF0, 0x55, 0xAA};
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 1.5f, 2);
    synth_hold(&y, 1, 60);
    synth_can(&y, 8, 0x123, hi, 2, (struct synth_can_opt){0});
    synth_can(&y, 8, 0x1ABCDEF0, runs, 8, (struct synth_can_opt){.ext = true});
    synth_can(&y, 8, 0x7FF, NULL, 4, (struct synth_can_opt){.rtr = true});
    synth_can(&y, 8, 0x456, hi, 1, (struct synth_can_opt){.no_ack = true});
    synth_can(&y, 8, 0x0F0, hi, 2, (struct synth_can_opt){.bad_crc = true});
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    struct can_cfg c8 = {8, 0.75f, 8, 0.75f};
    CHECK(can_decode(&d, &c8, &res) == 4 + 10 + 2 + 3 + 4);
    CHECK(CAN_ITEM(0, 0x123U, CAN_ID(2)) && CAN_ITEM(1, 0x48U, 0) && CAN_ITEM(2, 0x69U, 0));
    CHECK(res.item[3].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(CAN_ITEM(4, 0x1ABCDEF0U, CAN_ID(8) | DEC_F_EXT) && CAN_ITEM(5, 0x00U, 0) && CAN_ITEM(6, 0xFFU, 0));
    CHECK(CAN_ITEM(12, 0xAAU, 0) && res.item[13].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(CAN_ITEM(14, 0x7FFU, CAN_ID(4) | DEC_F_READ) && res.item[15].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(CAN_ITEM(16, 0x456U, CAN_ID(1)) && res.item[18].flags == DEC_F_STOP);  // nobody acknowledged
    CHECK(res.item[22].flags == (DEC_F_STOP | DEC_F_PARITY | DEC_F_ACK));
    CHECK(res.item[0].start >= 60 && res.item[0].start <= 61);  // from the SOF
    CHECK(res.good == 4);                                        // all but the last, listed or not
    struct dec_result none = {0};
    CHECK(can_decode(&d, &c8, &none) == 0 && none.good == 4 && none.overflow);
    d = to_dig(raw, bits, true);  // the other way round: not one
    can_decode(&d, &c8, &res);
    CHECK(res.good == 0);
    for (int cut = 0; cut < 2; cut++) {  // no EOF: its last bit dominant, or past the record's end
        synth_init(&y, raw, N, -40, 40, 1.5f, 2);
        synth_hold(&y, 1, 60);
        synth_can(&y, 8, 0x123, hi, 2, (struct synth_can_opt){0});
        y.t -= 4 * 8;
        if (!cut) synth_hold(&y, 0, 8);
        uint32_t whole = (uint32_t)y.t;
        synth_hold(&y, 1, N);
        d = to_dig(raw, bits, false);
        if (cut) d.n = whole - 8;
        CHECK(can_decode(&d, &c8, &res) == 4 && res.item[3].flags == (DEC_F_STOP | DEC_F_ACK) && res.good == 0);
    }

    // A stuff error ends its frame; the next frame decodes
    synth_init(&y, raw, N, -40, 40, 1.5f, 2);
    synth_hold(&y, 1, 60);
    synth_can(&y, 8, 0x100, runs, 2, (struct synth_can_opt){.no_stuff = true});
    synth_hold(&y, 0, 6 * 8);  // the error flag
    synth_hold(&y, 1, 11 * 8);
    synth_can(&y, 8, 0x123, hi, 2, (struct synth_can_opt){0});
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    can_decode(&d, &c8, &res);
    CHECK(res.n >= 5 && res.item[0].flags & DEC_F_FRAMING);  // within its ID
    unsigned last = res.n - 4;  // the good frame closes the list
    CHECK(CAN_ITEM(last, 0x123U, CAN_ID(2)) && res.item[last + 3].flags == (DEC_F_STOP | DEC_F_ACK));
    bool stuff_err = false;
    for (unsigned i = 0; i < last; i++) stuff_err |= (res.item[i].flags & DEC_F_FRAMING) != 0;
    CHECK(stuff_err);

    // A bit time 2 % off the set one, sampled at 60 %: the edges keep it in step
    synth_init(&y, raw, N, -40, 40, 1.5f, 2);
    synth_hold(&y, 1, 80);  // 8 bits of idle: a SOF needs 7
    for (int i = 0; i < 3; i++) synth_can(&y, 9.8f, 0x1ABCDEF0, runs, 8, (struct synth_can_opt){.ext = true});
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    struct can_cfg c10 = {10, 0.6f, 10, 0.75f}, c3 = {3, 0.75f, 3, 0.75f}, c95 = {10, 0.95f, 10, 0.75f};
    CHECK(can_decode(&d, &c10, &res) == 3 * 10 && res.item[29].flags == (DEC_F_STOP | DEC_F_ACK));
    CHECK(can_decode(&d, &c3, &res) < 0 && can_decode(&d, &c95, &res) < 0);

    // CAN FD at 500 k / 2 M (20 and 5 samples a bit): BRS frames of 2, 12 and 64 bytes (CRC-17 and CRC-21), one
    // without BRS, an extended one, a wrong stuff count, a wrong CRC; then a data phase too fast to read
    static uint8_t big[64];
    for (unsigned i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 37 + 1);
    synth_init(&y, raw, N, -40, 40, 1.0f, 2);
    synth_hold(&y, 1, 200);
    synth_can_fd(&y, 20, 5, 0x123, hi, 2, (struct synth_fd_opt){.brs = true});
    synth_can_fd(&y, 20, 5, 0x55, big, 9, (struct synth_fd_opt){.brs = true});
    synth_can_fd(&y, 20, 5, 0x7FF, big, 15, (struct synth_fd_opt){.brs = true});
    synth_can_fd(&y, 20, 5, 0x0F, hi, 1, (struct synth_fd_opt){0});
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    struct can_cfg fd = {20, 0.75f, 5, 0.75f};
    CHECK(can_decode(&d, &fd, &res) == (2 + 2) + (12 + 2) + (64 + 2) + (1 + 2));
    unsigned fdid = DEC_F_ADDR | DEC_F_FD | DEC_F_BRS, ok = DEC_F_STOP | DEC_F_FD | DEC_F_ACK, i = 0;
    CHECK(CAN_ITEM(0, 0x123U, fdid | 2U << DEC_F_DLC_SHIFT) && CAN_ITEM(1, 0x48U, 0) && CAN_ITEM(3, res.item[3].value, ok));
    i = 4;
    CHECK(CAN_ITEM(i, 0x55U, fdid | 9U << DEC_F_DLC_SHIFT) && CAN_ITEM(i + 12, big[11], 0) && res.item[i + 13].flags == ok);
    i += 14;
    CHECK(CAN_ITEM(i, 0x7FFU, fdid | 15U << DEC_F_DLC_SHIFT) && CAN_ITEM(i + 64, big[63], 0) && res.item[i + 65].flags == ok);
    CHECK(res.item[i + 65].value == crc21_divided(0x7FF, 15, big, 64));
    i += 66;
    CHECK(CAN_ITEM(i, 0x0FU, DEC_F_ADDR | DEC_F_FD | 1U << DEC_F_DLC_SHIFT) && res.item[i + 2].flags == ok);
    struct can_cfg fast = {20, 0.75f, 3, 0.75f};  // 3 samples a data bit: the BRS frames end at their ID
    can_decode(&d, &fast, &res);
    CHECK(res.item[0].flags == (fdid | DEC_F_FRAMING) && res.item[1].value == 0x55U);

    synth_init(&y, raw, N, -40, 40, 1.0f, 2);
    synth_hold(&y, 1, 200);
    synth_can_fd(&y, 20, 5, 0x1ABCDEF0, runs, 8, (struct synth_fd_opt){.ext = true, .brs = true});
    synth_can_fd(&y, 20, 5, 0x10, hi, 2, (struct synth_fd_opt){.brs = true, .bad_sbc = true});
    synth_can_fd(&y, 20, 5, 0x11, hi, 2, (struct synth_fd_opt){.brs = true, .bad_crc = true, .no_ack = true});
    synth_hold(&y, 1, N);
    d = to_dig(raw, bits, false);
    CHECK(can_decode(&d, &fd, &res) == (8 + 2) + (2 + 2) + (2 + 2));
    CHECK(CAN_ITEM(0, 0x1ABCDEF0U, fdid | DEC_F_EXT | 8U << DEC_F_DLC_SHIFT) && CAN_ITEM(8, 0xAAU, 0));
    CHECK(res.item[9].flags == ok && res.good == 1);
    CHECK(res.item[13].flags == (ok | DEC_F_PARITY));                      // the stuff count
    CHECK(res.item[17].flags == (DEC_F_STOP | DEC_F_FD | DEC_F_PARITY));  // the CRC, and nobody acknowledged
    CHECK(can_snap_rate(497000) == 500000 && can_snap_rate(123000) == 125000 && can_snap_rate(700000) == 700000);
}

static void test_visible(void) {
    struct dec_item it[] = {{100, 199, 1, 0}, {900, 1100, 2, 0}, {5000, 5100, 3, 0}, {6990, 7100, 4, 0},
                            {7200, 7300, 5, 0}};
    struct dec_result r = {it, 5, 5, false, 0, 0, 0, 0};
    struct dec_label l[8];
    // 1 ms/div: window from 999 - 147 = 852, 20 samples per column, 300 columns (852 .. 6851)
    unsigned n = dec_visible(&r, 852, 20, 300, l, 8);
    CHECK(n == 2);
    CHECK(l[0].value == 2 && l[0].x0 == 2 && l[0].x1 == 12 && !l[0].cut_left && !l[0].cut_right);
    CHECK(l[1].value == 3 && l[1].x0 == 207 && l[1].x1 == 212);
    n = dec_visible(&r, 1000, 20, 300, l, 8);  // 1000 .. 6999
    CHECK(n == 3 && l[0].cut_left && l[0].x0 == 0 && l[0].x1 == 5 && l[2].value == 4 && l[2].cut_right &&
          l[2].x1 == 299);
    CHECK(dec_visible(&r, 1000, 20, 300, l, 1) == 1);
}

// A list that fills before `keep` makes room by dropping items that end before it: what is left is the whole list's own
// end, I2C's ACK ends and stops and 1-Wire's presence on the right items
static void test_keep(void) {
    static struct dec_item full[200], few[8];
    for (unsigned proto = 0; proto < 2; proto++) {
        struct dig a, b = {0};
        if (proto == 0) {
            synth_init(&ya, raw, N, -50, 50, 1, 3);
            synth_init(&yb, raw2, N, -50, 50, 1, 3);
            both(1, 1, 20);
            for (unsigned f = 0; f < 16; f++) {
                i2c_start(3);
                i2c_byte(3, 0x50 << 1, 1);
                i2c_byte(3, 0x10 + f, f & 1);
                i2c_stop(3);
                both(1, 1, 30);
            }
            both(1, 1, N);
            a = to_dig(raw, bits, false);
            b = to_dig(raw2, bits2, false);
        } else {
            struct synth y;
            synth_init(&y, raw, N, -40, 40, 0.1f, 2);
            synth_hold(&y, 1, 30);
            for (unsigned f = 0; f < 12; f++) {
                synth_ow_reset(&y, 0.3f, f & 1);
                synth_ow_byte(&y, 0.3f, 0x40 + f);
            }
            synth_hold(&y, 1, N);
            a = to_dig(raw, bits, false);
        }
        struct dec_result all = {full, 200, 0, false, 0, 0, 0, 0}, part = {few, 8, 0, false, 0, 0, 0, 0};
        int n = proto ? onewire_decode(&a, 0.3f, &all) : i2c_decode(&a, &b, &all);
        CHECK(n >= 24 && !all.overflow);
        unsigned last = all.n - 8;  // keep the last 8: a list of 8 must end as those
        part.keep = all.item[last].end;
        n = proto ? onewire_decode(&a, 0.3f, &part) : i2c_decode(&a, &b, &part);
        CHECK(n >= 1 && n <= 8 && part.overflow);
        for (int i = 0; i < n; i++) CHECK(!memcmp(&few[n - 1 - i], &full[all.n - 1 - i], sizeof few[0]));
        CHECK(few[0].start <= full[last].start);
        part.keep = 0;  // none to drop: the first 8, as ever
        n = proto ? onewire_decode(&a, 0.3f, &part) : i2c_decode(&a, &b, &part);
        CHECK(n == 8 && part.overflow && !memcmp(few, full, 7 * sizeof few[0]));
    }
}

// Modbus from a list whose head was dropped: the first byte kept is a frame's fourth, 1 character after the last one
// dropped, so its frame isn't readable; the frames after it are
static void test_modbus_dropped(void) {
    static const uint8_t rd[] = {0x11, 0x03, 0x00, 0x6B, 0x00, 0x03};
    static const struct uart_fmt f8e1 = {8, UART_PARITY_EVEN, 1};
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 1.5f, 2);
    synth_hold(&y, 1, 400);
    for (unsigned f = 0; f < 5; f++) {
        mb_frame(&y, rd, 6, false, 99);
        synth_hold(&y, 1, 400);
    }
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    static struct dec_item full[200], few[30];
    struct dec_result all = {full, 200, 0, false, 0, 0, 0, 0}, part = {few, 30, 0, false, 0, 0, 0, 0};
    CHECK(uart_decode(&d, 10, &f8e1, &all) == 40);
    part.keep = full[11].start;  // the list is full at the 31st byte: 11 go, the second frame's first three among them
    CHECK(uart_decode(&d, 10, &f8e1, &part) == 29 && part.item[0].start == full[11].start && part.lost == full[10].end);
    modbus_frames(&part, N, 10, &f8e1, 9600, 0.5f);
    CHECK(part.n == 21);  // three frames of 7 items
    CHECK(part.item[0].start == full[16].start && part.item[0].flags == DEC_F_ADDR && part.item[0].value == 0x11);
}

// The same with a sender 2 % faster than the set rate: the first byte kept starts before the last dropped one's end, which
// is no silence (test_decode_fuzz, 2026-12-21: its gap wrapped, and the middle of a frame became an address and function)
static void test_modbus_dropped_fast(void) {
    static const uint8_t rd[] = {0x11, 0x03, 0x00, 0x6B, 0x00, 0x03};
    static const struct uart_fmt f8e1 = {8, UART_PARITY_EVEN, 1};
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 0, 0);
    synth_hold(&y, 1, 400);
    for (unsigned f = 0; f < 5; f++) {
        for (unsigned i = 0; i < 6; i++) synth_uart(&y, 9.8f, rd[i], 8, 2, 1);
        synth_hold(&y, 1, 500);
    }
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    static struct dec_item full[200], few[20];
    struct dec_result all = {full, 200, 0, false, 0, 0, 0, 0}, part = {few, 20, 0, false, 0, 0, 0, 0};
    CHECK(uart_decode(&d, 10, &f8e1, &all) == 30);
    part.keep = full[9].start;  // full at the 21st byte: 8 go, two of the second frame's among them
    CHECK(uart_decode(&d, 10, &f8e1, &part) > 0 && part.item[0].start < part.lost);
    uint16_t kept = part.item[0].start;
    modbus_frames(&part, N, 10, &f8e1, 9600, 0.5f);
    CHECK(part.item[0].start > kept && part.item[0].flags == DEC_F_ADDR && part.item[0].value == 0x11);
}

// A list full before the record's end (nothing to drop, or no more): the frame it cuts has no CRC item, where its last two
// bytes listed were taken for a wrong CRC; one whole before the first byte refused keeps its own
static void test_modbus_refused(void) {
    static const uint8_t rd[] = {0x11, 0x03, 0x00, 0x6B, 0x00, 0x03};
    static const struct uart_fmt f8e1 = {8, UART_PARITY_EVEN, 1};
    struct synth y;
    synth_init(&y, raw, N, -40, 40, 1.5f, 2);
    synth_hold(&y, 1, 400);
    for (unsigned f = 0; f < 5; f++) {
        mb_frame(&y, rd, 6, false, 99);
        synth_hold(&y, 1, 400);
    }
    synth_hold(&y, 1, N);
    struct dig d = to_dig(raw, bits, false);
    static struct dec_item few[20];
    struct dec_result part = {few, 20, 0, false, 0, 0, 0, 0};
    CHECK(uart_decode(&d, 10, &f8e1, &part) == 20 && part.overflow && part.cut > few[19].start);
    modbus_frames(&part, N, 10, &f8e1, 9600, 0.5f);
    CHECK(part.n == 18 && few[13].flags == DEC_F_STOP && few[14].flags == DEC_F_ADDR && few[17].value == 0x6B && few[17].flags == 0);
    part.cap = 16;  // full with the second frame's last byte
    CHECK(uart_decode(&d, 10, &f8e1, &part) == 16 && part.cut);
    modbus_frames(&part, N, 10, &f8e1, 9600, 0.5f);
    CHECK(part.n == 14 && few[13].value == 0x8776 && few[13].flags == DEC_F_STOP);
    part.cap = 20;
    CHECK(uart_decode(&d, 10, &f8e1, &part) == 20);
    dec_reset(&part);
    CHECK(part.cut == 0);
}

// Bits longer than 511 samples in the shortest long record are found
static void test_autobaud_8192(void) {
    enum { LONG = 8192 };
    static int8_t s[LONG];
    static uint8_t b[LONG / 8];
    struct synth y;
    synth_init(&y, s, LONG, -40, 40, 4, 3);
    synth_hold(&y, 1, 700);
    synth_uart(&y, 600, 0x55, 8, 0, 1);
    synth_hold(&y, 1, LONG);
    struct dig_level lv;
    CHECK(dig_levels(s, LONG, &lv));
    dig_threshold(s, LONG, &lv, false, b);
    struct dig d = {b, LONG};
    float p = uart_bit_samples(&d);
    CHECK(p > 590 && p < 610);
    d.n = 8000;  // stock's record: as ever
    CHECK(uart_bit_samples(&d) == 0);
}

int main(void) {
    test_keep();
    test_modbus_dropped();
    test_modbus_dropped_fast();
    test_modbus_refused();
    test_autobaud_8192();
    test_levels();
    test_uart_basic();
    test_uart_stream_cut();
    test_uart_limits();
    test_autobaud();
    test_i2c();
    test_spi();
    test_lin();
    test_can();
    test_can_crc21();
    test_modbus();
    test_onewire();
    test_mdio();
    test_ir();
    test_ws2812();
    test_visible();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
