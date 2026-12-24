#include "pinmap.h"

#define DATA 0x0000FFFFU
#define CONTROL 0x07FF0000U
#define NE (1U << 24)
#define NOE (1U << 25)
#define NWE (1U << 26)
#define IDLE (DATA | CONTROL)
#define GO 31U

static void wait(uint32_t cycles) {
    uint32_t t = hw_now();
    while (hw_now() - t < cycles) {
    }
}

static uint32_t code(uint32_t id) { return 0xD40000U | id << 8 | (~id & 0xFFU); }

// The lines in mask send their codes side by side: each bit is low 1/3 (a 1) or 2/3 (a 0) of 4.5 us, then high.
// Data lines never move together with NE and NOE, so nothing here can meet a driving FPGA
static void send(uint32_t mask, uint32_t go, uint32_t us) {
    uint32_t ones[24];
    for (uint32_t b = 0; b < 24U; b++) {
        ones[b] = 0;
        for (uint32_t i = 0; i < PM_LINES; i++) {
            if (code(go ? GO : i) >> (23U - b) & 1U) ones[b] |= 1U << i;
        }
        ones[b] &= mask;
    }
    hw_put(IDLE);
    hw_data_out((mask & DATA) != 0U);
    uint32_t start = hw_now();
    while (hw_now() - start < PM_US(us)) {
        hw_quiet(1);
        for (uint32_t b = 0; b < 24U; b++) {
            hw_put(IDLE & ~mask);
            wait(PM_US(3U) / 2U);
            hw_put((IDLE & ~mask) | ones[b]);
            wait(PM_US(3U) / 2U);
            hw_put(IDLE);
            wait(PM_US(3U) / 2U);
        }
        hw_quiet(0);
        hw_feed();
    }
    hw_data_out(0);
    wait(PM_US(2U));
}

static uint16_t rd(uint32_t a) {
    uint32_t lines = DATA | a << 16 | NWE;
    hw_put(lines | NOE);
    wait(PM_US(1U) / 4U);
    hw_put(lines);
    wait(PM_US(1U));
    uint16_t v = hw_get();
    hw_put(lines | NOE | NE);
    wait(PM_US(1U) / 4U);
    return v;
}

// Returns the time of NWE's rise, which is when the FPGA takes the write
static uint32_t wr(uint32_t a, uint32_t d) {
    uint32_t lines = d | a << 16 | NOE;
    hw_put(lines | NWE | NE);
    hw_data_out(1);
    wait(PM_US(1U) / 4U);
    hw_put(lines | NWE);
    wait(PM_US(1U) / 4U);
    hw_put(lines);
    wait(PM_US(1U) / 2U);
    hw_put(lines | NWE);
    uint32_t t = hw_now();
    wait(PM_US(1U) / 4U);
    hw_put(lines | NWE | NE);
    wait(PM_US(1U) / 4U);
    hw_data_out(0);
    return t;
}

static uint32_t rd32(uint32_t a) { return rd(a) | (uint32_t)rd(a + 1U) << 16; }

static uint32_t bits_set(uint32_t v) {
    uint32_t n = 0;
    for (; v; v &= v - 1U) n++;
    return n;
}

static void count(pm_count_t *c, uint32_t ball, int kind, uint32_t n) {
    wr(0x08, ball);
    hw_quiet(1);
    uint32_t t = wr(0x09, 1);
    if (n) hw_burst(kind, n);
    else wait(PM_US(200U));
    c->cycles = wr(0x09, 0) - t;
    hw_quiet(0);
    c->clocks = rd32(0x0A);
    c->highs = rd32(0x0C);
    c->falls = rd32(0x0E);
    hw_feed();
}

// Other gateware would take the codes for register writes, and stock's registers switch relays. Reading is harmless: the
// mapping gateware stays silent, leaving the pull-ups, or gives its ID if it still knows the lines
static int other_gateware(void) {
    hw_put(IDLE);
    hw_data_out(0);
    if (rd(0) == 0x464DU && rd(1) == 0xB9B2U) return 0;
    for (uint32_t a = 0; a < 256U; a++) {
        if (rd(a) != 0xFFFFU) return 1;
    }
    return 0;
}

// The FPGA learns the lines: PM_DONE when it answers, with the data bits that don't in *dead
static uint32_t connect(uint32_t hold_us, uint32_t rounds, uint32_t *used, uint32_t *dead) {
    *used = 0;
    if (other_gateware()) return PM_OTHER_GATEWARE;
    // Each round holds the codes twice as long: a visit to all balls takes 10 to 230 ms, by their traffic
    for (;; hold_us *= 2U) {
        if (*used == rounds) return PM_NO_ANSWER;
        ++*used;
        send(DATA, 0, hold_us);
        send(CONTROL, 0, hold_us);
        send(NWE, 1, hold_us);
        // ID and its complement: a line stuck either way, or left to its pull-up, is wrong in one of them
        *dead = (uint32_t)(rd(0) ^ 0x464DU) | (uint32_t)(rd(1) ^ 0xB9B2U);
        if (bits_set(*dead) <= 8U) return PM_DONE;
    }
}

uint32_t pm_reload(uint32_t from, uint32_t hold_us, uint32_t rounds) {
    uint32_t used, dead;
    uint32_t state = connect(hold_us, rounds, &used, &dead);
    if (state != PM_DONE) return state;
    wr(0x10, from);
    if (dead || rd(0x10) != from) return PM_NO_ANSWER;
    wr(0x11, 0xB007);
    return PM_DONE;
}

void pm_run(pm_result_t *r, uint32_t hold_us, uint32_t rounds) {
    for (uint32_t i = 0; i < sizeof *r / 4U; i++) ((uint32_t *)r)[i] = 0;
    r->magic = PM_MAGIC;
    r->size = sizeof *r;
    r->state = connect(hold_us, rounds, &r->rounds, &r->dead);
    if (r->state != PM_DONE) return;
    uint32_t good = DATA & ~r->dead;
    r->version = rd(0x02);
    r->balls = rd(0x03);
    r->seen = rd(0x04);
    r->twice = rd(0x05) | (uint32_t)rd(0x07) << 16;
    for (uint32_t i = 0; i < PM_LINES; i++) r->map[i] = rd(0x40U + i);
    for (uint32_t a = 0x80; a < 0x100U; a++) {
        if ((rd(a) ^ ((~a & 0xFFU) << 8 | a)) & good) r->echo_errors++;
    }
    for (uint32_t i = 0; i < 32U; i++) {
        uint32_t v = i < 16U ? 1U << i : DATA & ~(1U << (i - 16U));
        wr(0x06, v);
        if ((rd(0x06) ^ v) & good) r->scratch_errors++;
    }
    if (r->dead == 0U) {  // the counts need every bit
        for (uint32_t b = 0; b < r->balls && b < PM_BALLS; b++) count(&r->survey[b], b, 0, 0);
        r->burst_n = 2000;
        for (uint32_t i = 0; i < 4U; i++) {
            uint32_t line = i == 1U ? 25U : i == 3U ? 26U : 24U;
            count(&r->burst[i], r->map[line] & 0xFFU, i >= 2U, r->burst_n);
        }
        r->burst_read = rd(0x06);
    }
}
