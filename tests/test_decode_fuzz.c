// Random records into every decoder of src/decode/, under ASan and UBSan: the protocols' own frames at random rates, cut,
// damaged and mixed with random runs, and plain noise, decoded with right and wrong settings as decode_scpi.c calls them.
//   test_decode_fuzz [records [seed [first record]]]
// Record i of a seed is the same whatever ran before it: a failure names both, and that record runs alone. The records run
// in a child process, so the parent can name the one a sanitizer or the alarm ended.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "decode/decode.h"
#include "synth.h"

enum { UART, MODBUS, LIN, CAN, I2C, SPI, ONEWIRE, MDIO, IR, WS2812, PROTOS };
static const char *const names[PROTOS] = {"UART", "Modbus", "LIN", "CAN", "I2C", "SPI", "1-Wire", "MDIO", "IR", "WS2812"};

#define LIST 200U      // decode_scpi.h's DECODE_MAX
#define WHOLE 30000U   // a list no record here fills
#define STUCK_S 60U    // no 1024 records take that long

static unsigned long seed = 1;
static struct now {  // shared with the parent
    unsigned long record;
    int proto;
    uint32_t n;
} *now;
static int proto, failures;
static uint32_t n;  // the record's samples

static void where(void) {
    printf("FAILED: seed %lu, record %lu (%s, %u samples); alone: test_decode_fuzz 1 %lu %lu\n", seed, now->record,
           names[now->proto], (unsigned)now->n, seed, now->record);
}

#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); \
            where();                                            \
            failures++;                                         \
        }                                                       \
    } while (0)

// --- random numbers: xorshift64*, started anew for each record. One draw a statement (or behind ?:), as the compilers
// evaluate arguments, operands and initialisers in different orders: the records must be the same with each

static uint64_t state;
static uint32_t rnd(void) {
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (uint32_t)(state * 0x2545F4914F6CDD1DULL >> 32);
}
static uint32_t below(uint32_t m) { return rnd() % m; }
static bool one_in(uint32_t m) { return below(m) == 0; }
static float between(float a, float b) { return a + (b - a) * (float)(rnd() >> 8) / 16777216.0f; }
// From A up, small values as likely as each doubling
static float spread(float a, unsigned doublings) {
    a *= (float)(1UL << below(doublings));
    return a * between(1, 2);
}

static void start_record(unsigned long i) {
    now->record = i;
    state = ((uint64_t)seed << 32 | (uint32_t)i) * 0x9E3779B97F4A7C15ULL;
    state ^= state >> 29;
    if (!state) state = 1;
}

// --- records

struct setup {
    float spb, spus;
    uint32_t baud;
    struct uart_fmt fmt;
    struct can_cfg can;
    struct lin_cfg lin;
    struct spi_cfg spi;
};

static struct setup random_setup(void) {
    struct setup s = {.fmt.parity = (enum uart_parity)below(3), .baud = 9600};
    s.spb = spread(4, one_in(8) ? 18 : 5);
    s.fmt.bits = (uint8_t)(5 + below(4));
    s.fmt.stop = (uint8_t)(1 + below(2));
    s.spi.mode = (uint8_t)below(4);
    s.spi.lsb_first = one_in(2);
    s.spi.bits = (uint8_t)(1 + below(8));
    if (one_in(2)) s.baud = 300 + below(3000000);
    // Samples per microsecond from each protocol's least
    s.spus = proto == IR ? spread(IR_MIN_SAMPLES / 560, 6) : proto == WS2812 ? spread(WS2812_MIN_SAMPLES / 0.4f, 4)
             : proto == ONEWIRE ? spread(ONEWIRE_MIN_SAMPLES / 15, 4) : s.spb * (float)s.baud / 1e6f;
    float least = one_in(8) ? 0.1f : 0.5f;
    s.can.spb = s.spb;
    s.can.sp = between(least, 0.9f);
    s.can.dsp = between(least, 0.9f);
    s.can.dspb = s.spb / (float)(1 + below(8));
    if (s.can.dspb < CAN_MIN_SPB && !one_in(8)) s.can.dspb = CAN_MIN_SPB;
    s.lin.classic = one_in(2);
    for (int i = 0; i < 64; i++) s.lin.len[i] = (uint8_t)(one_in(2) ? 0 : 1 + below(8));
    return s;
}

static struct synth ya, yb;  // the record's lines; yb: SCL, data and MDIO

static void both(int a, int b, float dur) {
    synth_hold(&ya, a, dur);
    synth_hold(&yb, b, dur);
}

static void both_random(float dur) {
    int a = (int)below(2), b = (int)below(2);
    both(a, b, dur);
}

// Clocks on yb with data on ya, now and then a START or STOP (the data moves while the clock is high) or a gap
static void clocks(float q) {
    int d = (int)below(2);
    for (unsigned i = 1 + below(40); i-- > 0;) {
        both(d, 0, q);
        d = (int)below(2);
        both(d, 0, q);
        both(d, 1, q);
        if (one_in(12)) d = !d;
        both(d, 1, one_in(30) ? between(1, 20) * q : q);
    }
}

static void i2c_frame(float q) {
    both(1, 1, 4 * q);
    both(0, 1, 2 * q);  // START
    unsigned k = 9 * (1 + below(4));
    if (one_in(6)) k -= below(9);  // cut short
    while (k-- > 0) {
        int d = (int)below(2);
        both(ya.level, 0, q);
        both(d, 0, q);
        both(d, 1, 2 * q);
    }
    both(ya.level, 0, q);
    both(0, 0, q);
    both(0, 1, q);
    both(1, 1, 2 * q);  // STOP
}

// One frame of the protocol, its fields random, at S's rate or a little off it
static void frame(const struct setup *s) {
    uint8_t data[64];
    for (unsigned i = 0; i < sizeof data; i++) data[i] = (uint8_t)(one_in(3) ? 0xFF * below(2) : rnd());
    float off = one_in(3) ? between(0.93f, 1.07f) : between(0.995f, 1.005f), spb = s->spb * off, us = s->spus * off;
    int par = s->fmt.parity == UART_PARITY_ODD ? 1 : s->fmt.parity == UART_PARITY_EVEN ? 2 : 0;
    unsigned mask = (1U << s->fmt.bits) - 1U;
    uint32_t a, b, c;
    switch (proto) {
    case MODBUS: {
        unsigned len = 2 + below(8);
        uint16_t crc = 0xFFFF;
        for (unsigned i = 0; i < len; i++) crc = modbus_crc(crc, data[i]);
        data[len++] = (uint8_t)crc;
        data[len++] = (uint8_t)(crc >> 8);
        for (unsigned i = 0; i < len; i++) synth_uart(&ya, spb, data[i] & mask, s->fmt.bits, par, s->fmt.stop);
        synth_hold(&ya, 1, between(20, 80) * spb);
        break;
    }
    case LIN: {
        unsigned id = below(64), len = s->lin.len[id] ? s->lin.len[id] : 1 + below(8), sum = one_in(2) ? 0 : lin_pid((uint8_t)id);
        synth_hold(&ya, 0, between(10, 16) * spb);
        synth_hold(&ya, 1, between(1, 3) * spb);
        synth_uart(&ya, spb, 0x55, 8, 0, 1);
        synth_uart(&ya, spb, one_in(8) ? data[60] : lin_pid((uint8_t)id), 8, 0, 1);
        for (unsigned i = 0; i < len; i++) {
            sum += data[i];
            if (sum > 255U) sum -= 255U;
            synth_uart(&ya, spb, data[i], 8, 0, 1);
        }
        if (!one_in(8)) synth_uart(&ya, spb, ~sum & 0xFFU, 8, 0, 1);
        synth_hold(&ya, 1, between(0, 30) * spb);
        break;
    }
    case CAN:
        synth_hold(&ya, 1, between(0, 9) * spb);
        a = rnd(), b = rnd();
        c = rnd() & (a & 1U ? 0x1FFFFFFFU : 0x7FFU);  // the ID
        if (one_in(2)) synth_can(&ya, spb, c, data, b % 9, (struct synth_can_opt){a & 1U, a >> 1 & 1U, !(a >> 2 & 3U), !(a >> 4 & 3U), !(a >> 6 & 7U)});
        else synth_can_fd(&ya, spb, s->can.dspb * off, c, data, b % 16, (struct synth_fd_opt){a & 1U, a >> 1 & 1U, !(a >> 2 & 3U), !(a >> 4 & 3U), !(a >> 6 & 7U)});
        break;
    case I2C: i2c_frame(spb / 4 + 0.5f); break;
    case SPI: clocks(spb / 4 + 0.5f); break;
    case MDIO:
        a = rnd(), b = rnd(), c = one_in(4) ? below(4) : 2;  // c: the turnaround
        synth_mdio(&yb, &ya, spb / 2, 1 + (a & 31U), !!(a >> 5 & 7U), a >> 8 & 3U, a >> 10 & 31U, a >> 15 & 31U, c, b >> 16);
        break;
    case ONEWIRE:
        if (one_in(3)) synth_ow_reset(&ya, us, !one_in(5));
        for (unsigned i = below(10); i-- > 0;) synth_ow_byte(&ya, us, one_in(4) ? 0x33U : data[i]);
        synth_hold(&ya, 1, between(0, 200) * us);
        break;
    case IR:
        a = rnd(), b = one_in(2) ? rnd() : (data[0] | (~data[0] & 0xFFU) << 8) * 0x10001U;
        if (one_in(3)) synth_nec(&ya, us, !(a & 3U), b);
        else if (one_in(2)) synth_rc5(&ya, us, a & 1U, a >> 1 & 31U, a >> 6 & 127U);
        else {
            unsigned mode = a & 1U ? 0 : a >> 1 & 7U;
            synth_rc6(&ya, us, mode, a >> 4 & 1U, b, mode || !(a >> 5 & 7U) ? 1 + (a >> 8 & 31U) : 16);
        }
        break;
    case WS2812:
        if (one_in(3)) synth_hold(&ya, 0, between(48, 70) * us);
        for (unsigned i = 1 + below(12); i-- > 0;) {
            a = rnd() >> 8;
            synth_ws2812(&ya, us, a, one_in(12) ? 1 + (int)below(24) : 24);
        }
        break;
    default:
        synth_uart(&ya, spb, data[0] & mask, s->fmt.bits, par, s->fmt.stop);
        if (one_in(6)) synth_hold(&ya, 1, between(0, 30) * spb);
    }
}

static void damage(int8_t *line) {
    for (unsigned i = below(6); i-- > 0;) {
        uint32_t a = below(n), len = one_in(2) ? 1 + below(4) : 1 + below(n);
        if (one_in(3)) len = len < n / 8 ? len : n / 8 + 1;
        memset(line + a, one_in(2) ? 40 : -40, len < n - a ? len : n - a);
    }
}

static void make_record(const struct setup *s, int8_t *a, int8_t *b) {
    if (one_in(12)) {  // noise, plain or in runs
        unsigned run = 1 + below(one_in(2) ? 1 : 60);
        for (uint32_t i = 0; i < n; i++) {
            a[i] = i % run ? a[i - 1] : (int8_t)rnd();
            b[i] = i % run ? b[i - 1] : (int8_t)rnd();
        }
        return;
    }
    float edge = one_in(2) ? 0 : between(0, 3);
    int noise = one_in(2) ? 0 : (int)below(one_in(6) ? 60 : 12);
    synth_init(&ya, a, n, -40, 40, edge, noise);
    synth_init(&yb, b, n, -40, 40, edge, noise);
    ya.seed = rnd(), yb.seed = rnd();
    float unit = proto == ONEWIRE ? 15 * s->spus : proto == IR ? 444 * s->spus : proto == WS2812 ? 0.4f * s->spus : s->spb;
    both_random(between(0, 12) * unit);
    ya.t -= between(0, 40) * unit;  // the record may start inside the first frame (negative times aren't drawn)
    yb.t = ya.t;
    int guard = 0;
    while (ya.t < (float)n && guard++ < 20000) {
        if (one_in(10)) {  // runs of random lengths
            for (unsigned i = below(12); i-- > 0;) both_random(between(0.3f, 14) * unit);
        } else frame(s);
        if (yb.t < ya.t) synth_hold(&yb, yb.level, ya.t - yb.t);
    }
    if (one_in(3)) damage(a);
    if (one_in(3)) damage(b);
}

// --- decoding

// As decode_scpi.c calls them: A the serial line, SDA, SPI's clock or MDC
static int decode(const struct dig *a, const struct dig *b, const struct setup *s, struct dec_result *r) {
    switch (proto) {
    case UART: return uart_decode(a, s->spb, &s->fmt, r);
    case MODBUS:
        if (uart_decode(a, s->spb, &s->fmt, r) < 0) return -1;
        modbus_frames(r, a->n, s->spb, &s->fmt, s->baud, s->spus);
        return r->n;
    case LIN: return lin_decode(a, s->spb, &s->lin, r);
    case CAN: return can_decode(a, &s->can, r);
    case I2C: return i2c_decode(a, b, r);
    case SPI: return spi_decode(b, a, &s->spi, r);
    case ONEWIRE: return onewire_decode(a, s->spus, r);
    case MDIO: return mdio_decode(b, a, r);
    case IR: return ir_decode(a, s->spus, r);
    default: return ws2812_decode(a, s->spus, r);
    }
}

static struct dec_result list(unsigned cap) {  // exactly CAP items: ASan sees a write past them
    return (struct dec_result){.item = malloc(cap * sizeof(struct dec_item)), .cap = (uint16_t)cap};
}

static unsigned long found[PROTOS];
static unsigned flags_seen[PROTOS];
static unsigned long good_can, good_flipped;

static void check_items(const struct dec_result *r, int ret) {
    CHECK(ret == r->n || (ret == -1 && r->n == 0));
    CHECK(r->n <= r->cap);
    for (unsigned i = 0; i < r->n; i++) {
        const struct dec_item *it = &r->item[i];
        CHECK(it->start <= it->end && it->end < n);
        CHECK(!i || it->start >= it[-1].start);
        flags_seen[proto] |= it->flags;
    }
    found[proto] += r->n;
}

// The screen's labels for a random window
static void check_labels(const struct dec_result *r) {
    struct dec_label l[40];
    uint32_t columns = 1 + below(300), step = one_in(2) ? below(2000) : below(1U << 26);
    bool fine = one_in(2);
    int32_t from = (int32_t)below(2 * n + 2) - (int32_t)(n / 2);
    unsigned k = fine ? dec_visible16(r, (int64_t)from * 65536 + (int64_t)below(65536), step, columns, l, 40)
                      : dec_visible(r, from, step & 0xFFFFU, columns, l, 40);
    CHECK(k <= 40);
    for (unsigned i = 0; i < k; i++) CHECK(l[i].x0 <= l[i].x1 && l[i].x1 < columns);
}

// A list too short keeps some of the whole list's items, unchanged and in order; Modbus begins no frame inside another
static void check_short(const struct dig *a, const struct dig *b, const struct setup *s) {
    struct dec_result whole = list(WHOLE), part = list(1 + below(40));
    decode(a, b, s, &whole);
    part.keep = one_in(4) ? 0 : below(n);
    check_items(&part, decode(a, b, s, &part));
    CHECK(!whole.overflow);
    unsigned k = 0;
    for (unsigned i = 0; i < part.n; i++) {
        const struct dec_item *p = &part.item[i];
        if (proto == MODBUS) {
            if (!(p->flags & DEC_F_ADDR)) continue;
            while (k < whole.n && (whole.item[k].start != p->start || !(whole.item[k].flags & DEC_F_ADDR))) k++;
        } else {
            while (k < whole.n && (whole.item[k].start != p->start || whole.item[k].end != p->end || whole.item[k].value != p->value)) k++;
        }
        CHECK(k < whole.n);
        if (k >= whole.n) break;
        k++;
    }
    free(whole.item);
    free(part.item);
}

// A record thresholded in pieces, as a long one is, gives the same bits
static void check_pieces(const int8_t *s, const struct dig_level *lv, const uint8_t *want) {
    uint32_t hist[256] = {0}, piece = 8U * (1 + below(200));
    struct dig_level got;
    for (uint32_t i = 0; i < n; i += piece) dig_count(s + i, n - i < piece ? n - i : piece, hist);
    dig_hist_levels(hist, n, &got);
    CHECK(!memcmp(&got, lv, sizeof got));
    uint8_t *bits = calloc((n + 7) / 8, 1);
    int st = s[0] > (lv->lo + lv->hi) / 2;
    for (uint32_t i = 0; i < n; i += piece) dig_threshold_on(s + i, n - i < piece ? n - i : piece, lv, false, bits + i / 8, &st);
    CHECK(!memcmp(bits, want, (n + 7) / 8));
    free(bits);
}

static void one_record(unsigned long i) {
    start_record(i);
    proto = (int)below(PROTOS);
    bool pair = proto == I2C || proto == SPI || proto == MDIO;
    n = one_in(400) ? (pair ? 32768U : 65536U) : one_in(20) ? 1 + below(20) : one_in(2) ? 1 + below(1500) : 1 + below(8000);
    now->proto = proto, now->n = n;
    struct setup s = random_setup();
    int8_t *raw = malloc(n), *raw2 = malloc(n);
    uint8_t *bits = calloc((n + 7) / 8, 1), *bits2 = calloc((n + 7) / 8, 1);
    make_record(&s, raw, raw2);
    struct dig_level lv, lv2;
    dig_levels(raw, n, &lv);
    dig_levels(raw2, n, &lv2);
    dig_threshold(raw, n, &lv, false, bits);
    dig_threshold(raw2, n, &lv2, false, bits2);
    if (one_in(8)) check_pieces(raw, &lv, bits);
    struct dig a = {bits, n}, b = {bits2, n};
    if (one_in(6)) s = random_setup();  // other settings than the signal's
    if (one_in(4)) {                    // the detected rate, as AUTO
        float p = uart_bit_samples(&a);
        CHECK(p >= 0 && p <= (float)n);
        if (p > 0) {
            uint32_t rate = proto == CAN ? can_snap_rate(1e6f / p) : uart_snap_baud(1e6f / p);
            s.spb = s.can.spb = 1e6f / (float)(rate ? rate : 1U);
            if (s.can.dspb > s.spb) s.can.dspb = s.spb;
        }
    }
    if (one_in(10)) now->proto = proto = (int)below(PROTOS);  // another protocol's signal
    struct dec_result r = list(LIST);
    r.keep = n > 8000 ? (n - 8000) / 2 : 0;
    check_items(&r, decode(&a, &b, &s, &r));
    check_labels(&r);
    if (one_in(4)) check_short(&a, &b, &s);
    if (proto == CAN) {  // the other way round, as decode_scpi.c asks it: no list to write to, never good both ways
        struct dec_result none = {0};
        CHECK(r.overflow || 2U * r.good <= r.n);
        for (uint32_t k = 0; k < (n + 7) / 8; k++) bits[k] = (uint8_t)~bits[k];
        decode(&a, &b, &s, &none);
        CHECK(!r.good || !none.good);
        good_can += r.good, good_flipped += none.good;
    }
    free(r.item);
    free(raw), free(raw2), free(bits), free(bits2);
}

static int run(unsigned long records, unsigned long first) {
    for (unsigned long i = first; i < first + records && failures < 10; i++) {
        if ((i - first) % 1024 == 0) alarm(STUCK_S);
        one_record(i);
    }
    for (int p = 0; p < PROTOS; p++) {
        printf("%-7s %8lu items, flags %04X\n", names[p], found[p], flags_seen[p]);
        if (records >= 20000 && !failures && found[p] < records / 20) {  // the records must reach the decoder's inside
            printf("FAILED: too few items\n");
            failures++;
        }
    }
    printf("CAN frames read right: %lu, the other way round %lu\n", good_can, good_flipped);
    printf("%lu records from %lu, seed %lu: %d failures\n", records, first, seed, failures);
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    unsigned long records = argc > 1 ? strtoul(argv[1], NULL, 0) : 20000, first = argc > 3 ? strtoul(argv[3], NULL, 0) : 0;
    if (argc > 2) seed = strtoul(argv[2], NULL, 0);
    now = mmap(NULL, sizeof *now, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    if (now == MAP_FAILED) return 1;
    pid_t child = fork();
    if (child == 0) exit(run(records, first) ? 2 : 0);  // 2: said where already
    int status = -1;
    if (child < 0 || waitpid(child, &status, 0) != child) return 1;
    if (WIFEXITED(status) && (WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == 2)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) printf("ended by signal %d (%d: no end within %u s)\n", WTERMSIG(status), SIGALRM, STUCK_S);
    where();
    return 1;
}
