// waves.c (the waveform records saved with screenshots) on the fake chip: a record stored and read back, one or two
// channels, the reader held off and cancelled, a failed read, the ring keeping the newest 20, the records found again
// after a reboot, a power cut at every step of a store (the record whole or absent, the older ones untouched), and no
// write outside the records' area.
#include <stdio.h>
#include <string.h>

#include "dataflash.h"
#include "fake_dataflash.h"
#include "waves.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static int8_t buf[WAVE_LEN_MAX];
static unsigned reads;
static bool read_fails;

static int8_t count_of(uint32_t seq, int ch, uint32_t i) { return (int8_t)((i * (7U + (unsigned)ch) + seq * 31U) % 201U) - 100; }
static uint32_t cur_seq;  // the record the reader gives

static int reader(int ch, int8_t *dst, unsigned n) {
    reads++;
    if (read_fails) return -1;
    for (unsigned i = 0; i < n; i++) dst[i] = count_of(cur_seq, ch, i);
    return (int)n;
}

static void pass(bool may_read, bool cancel) {
    fd.now_ns += 1000000U;
    waves_poll(may_read, cancel);
}

static unsigned idle(void) {
    unsigned n = 0;
    while ((waves_active() || waves_busy()) && n < 100000 && !fd.cut) {
        pass(true, false);
        n++;
    }
    return n;
}

static void boot(void) {
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    waves_init(reader, buf);
}

static void fresh(void) {
    fd_reset();
    fd.erase_us = 30000;
    boot();
    idle();
}

static struct wave_meta meta(uint32_t seq, uint8_t mask, uint32_t len) {
    struct wave_meta m;
    memset(&m, 0, sizeof m);
    m.seq = seq;
    m.ms = 1000U + seq;
    m.chmask = mask;
    m.len = len;
    m.rate = 1e6f;
    m.trig = 4000.5f;
    m.vdiv[0] = 0.5f;
    m.vdiv[1] = 2.0f;
    m.pos[0] = -25;
    m.pos[1] = 40;
    return m;
}

static bool store(uint32_t seq, uint8_t mask, uint32_t len) {
    struct wave_meta m = meta(seq, mask, len);
    cur_seq = seq;
    if (!waves_request(&m)) return false;
    idle();
    return !waves_busy();
}

// The record of SEQ is stored whole: its header and every count of each channel
static bool holds(uint32_t seq, uint8_t mask, uint32_t len) {
    struct wave_meta m, want = meta(seq, mask, len);
    unsigned slot;
    if (!waves_find(seq, want.ms, &m, &slot)) return false;
    if (m.seq != seq || m.chmask != mask || m.len != len || m.rate != want.rate || m.trig != want.trig ||
        m.vdiv[0] != want.vdiv[0] || m.vdiv[1] != want.vdiv[1] || m.pos[0] != want.pos[0] || m.pos[1] != want.pos[1]) {
        return false;
    }
    static int8_t got[WAVE_LEN_MAX];
    unsigned c = 0;
    for (int ch = 1; ch <= 2; ch++) {
        if (!(mask & (1U << (ch - 1)))) continue;
        if (!waves_read(slot, &m, c++, 0, got, len)) return false;
        for (uint32_t i = 0; i < len; i++) {
            if (got[i] != count_of(seq, ch, i)) return false;
        }
    }
    int8_t one;
    return !waves_read(slot, &m, c, 0, &one, 1) && !waves_read(slot, &m, 0, len, &one, 1) && waves_read(slot, &m, 0, len - 1U, &one, 1);
}

static void basic(void) {
    fresh();
    uint32_t sig = waves_signature();
    CHECK(store(5, 3, 8000) && holds(5, 3, 8000) && waves_signature() != sig);
    CHECK(store(6, 2, 1234) && holds(6, 2, 1234) && holds(5, 3, 8000));
    struct wave_meta m;
    unsigned slot;
    CHECK(!waves_find(5, 9999, &m, &slot) && !waves_find(7, 1007, &m, &slot));  // number and time must both match
    struct wave_meta bad = meta(9, 0, 100);
    CHECK(!waves_request(&bad));
    bad = meta(9, 1, 0);
    CHECK(!waves_request(&bad));
    bad = meta(9, 1, WAVE_LEN_MAX + 1U);
    CHECK(!waves_request(&bad));
    CHECK(fd.wave_touched > 0 && fd_clean_waves());

    // held off: nothing read until the buffer is free; one request at a time
    struct wave_meta a = meta(7, 1, 500);
    cur_seq = 7;
    reads = 0;
    CHECK(waves_request(&a) && waves_busy() && waves_waiting() && !waves_request(&a));
    for (int i = 0; i < 500; i++) pass(false, false);
    CHECK(reads == 0 && waves_busy() && waves_waiting());
    // cancelled before the read: nothing stored, and the next works
    pass(false, true);
    CHECK(!waves_busy() && !waves_find(7, 1007, &m, &slot));
    idle();
    // a failed read: dropped
    read_fails = true;
    store(8, 3, 100);
    CHECK(!waves_busy() && !waves_find(8, 1008, &m, &slot));
    read_fails = false;
    // cancelled after the first channel was programmed: the slot is made blank again
    a = meta(9, 3, 8000);
    cur_seq = 9;
    CHECK(waves_request(&a));
    while (waves_waiting()) pass(true, false);
    for (int i = 0; i < 3; i++) pass(true, false);  // some pages of the first channel programmed
    CHECK(waves_busy() && !waves_waiting());
    pass(true, true);
    CHECK(!waves_busy() && !waves_find(9, 1009, &m, &slot));
    idle();
    CHECK(store(10, 3, 8000) && holds(10, 3, 8000) && holds(5, 3, 8000) && holds(6, 2, 1234) && fd_clean_waves());
}

// The ring: the newest 20 of 25 kept, also after a reboot
static void ring(void) {
    fresh();
    for (uint32_t s = 1; s <= 25; s++) CHECK(store(s, (uint8_t)(1U + s % 3U), 1000U + s));
    for (uint32_t s = 1; s <= 25; s++) CHECK(holds(s, (uint8_t)(1U + s % 3U), 1000U + s) == (s > 5));
    fd_power_cycle();
    boot();
    idle();
    for (uint32_t s = 1; s <= 25; s++) CHECK(holds(s, (uint8_t)(1U + s % 3U), 1000U + s) == (s > 5));
    CHECK(store(26, 3, 8000) && holds(26, 3, 8000) && !holds(6, 1, 1006) && holds(7, 2, 1007) && fd_clean_waves());
}

// A power cut at step K of a store: after the reboot the record is whole or absent, the one before untouched
static void cuts(void) {
    unsigned whole = 0, absent = 0;
    for (long k = 0; k < 17000; k += 113) {
        for (int tear = 0; tear < 2; tear++) {
            fresh();
            CHECK(store(1, 3, 8000));
            fd.tear = tear;
            fd.steps = 0;
            fd.budget = k;
            struct wave_meta m = meta(2, 3, 8000);
            cur_seq = 2;
            waves_request(&m);
            idle();
            fd_power_cycle();
            fd.tear = 0;
            boot();
            idle();
            CHECK(holds(1, 3, 8000));
            unsigned slot;
            struct wave_meta got;
            if (waves_find(2, 1002, &got, &slot)) {
                CHECK(holds(2, 3, 8000));
                whole++;
            } else {
                absent++;
            }
            CHECK(store(3, 1, 4000) && holds(3, 1, 4000) && fd_clean_waves());
        }
    }
    CHECK(whole > 0 && absent > 0);
}

static void no_chip(void) {
    fd_reset();
    fd.id[0] = 0xEF;
    df_init(&fd_bus);
    df_open();
    waves_init(reader, buf);
    struct wave_meta m = meta(1, 3, 100);
    CHECK(!waves_request(&m) && !waves_active() && !waves_busy());
    for (int i = 0; i < 100; i++) pass(true, false);
    CHECK(fd.progs == 0 && fd.erases == 0);
}

int main(void) {
    basic();
    ring();
    cuts();
    no_chip();
    printf(fails ? "test_waves: %d failures\n" : "test_waves: all passed\n", fails);
    return fails ? 1 : 0;
}
