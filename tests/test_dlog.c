// dlog.c (the decode log in the data flash) on the fake chip: frames, dead windows and items across sector edges, the
// RAM queue and the sector ahead erased without waiting, several logs and a full one, the logs found again after a
// reboot, a power cut at every step (every record that is read is whole and in order), and no write outside the area.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clock.h"
#include "dataflash.h"
#include "dlog.h"
#include "fake_dataflash.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint32_t now;  // ms

static bool fd_clean_dlog(void) { return fd_clean_any() && fd.shot_touched == 0 && fd.ref_touched == 0 && fd.mlog_touched == 0 && fd.wave_touched == 0; }

static void pass(void) {
    now += 10;
    fd.now_ns += 10000000ULL;
    dlog_poll(now);
}

static void run_ms(uint32_t ms) {
    for (uint32_t t = 0; t < ms && !fd.cut; t += 10) pass();
}

static void boot(void) {
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    dlog_set_clock(fd_us);
    dlog_init();
}

static void fresh(void) {
    fd_reset();
    now = 0;
    boot();
}

// Frame i: 4 + i % 20 bytes whose first is i, sent at t = 1000 * i us; every 7th has a bad CRC
static unsigned fill(unsigned i, uint8_t *d) {
    unsigned n = 4U + i % 20U;
    for (unsigned k = 0; k < n; k++) d[k] = (uint8_t)(i + k * 3U);
    return n;
}

static bool put_frame(unsigned i) {
    uint8_t d[32];
    unsigned n = fill(i, d);
    return dlog_frame(1000ULL * i, i % 7U == 0 ? DLOG_F_CRCBAD : 0U, 500U + i, 9600, d, n);
}

struct tally {
    unsigned frames, gaps, items, ends, bad;
    unsigned next;  // the frame index expected next
    uint32_t windows, dead;
};

// Reads the whole log SESSION back and checks every record against put_frame
static void readback(uint32_t session, struct tally *t, bool strict) {
    static uint8_t sec[DF_SECTOR];
    memset(t, 0, sizeof *t);
    struct dlog_view l[DLOG_VIEWS];
    unsigned n = dlog_list(l);
    for (unsigned j = 0; j < n; j++) {
        if (l[j].session != session) continue;
        for (uint32_t k = l[j].first; k < l[j].first + l[j].sectors; k++) {
            CHECK(dlog_read_sector(session, k, sec));
            struct dlog_rec r;
            uint32_t off = 0;
            while (dlog_next(sec + DLOG_TAG_LEN, &off, &r)) {
                if (r.type == DLOG_FRAME) {
                    uint8_t d[32];
                    unsigned i = t->next;
                    if (strict) {
                        unsigned want = fill(i, d);
                        if (r.n != want || memcmp(r.data, d, want) || r.t != 1000ULL * i || r.dur != 500U + i || r.baud != 9600U ||
                            ((r.flags & DLOG_F_CRCBAD) != 0) != (i % 7U == 0)) {
                            t->bad++;
                        }
                    }
                    t->next++;
                    t->frames++;
                } else if (r.type == DLOG_GAP) {
                    t->gaps++;
                    t->windows += r.windows;
                    t->dead += r.dead;
                } else if (r.type == DLOG_ITEM) {
                    t->items++;
                } else if (r.type == DLOG_END) {
                    t->ends++;
                } else {
                    t->bad++;
                }
            }
        }
    }
}

static void basic(void) {
    fresh();
    struct dlog_view l[DLOG_VIEWS];
    CHECK(dlog_list(l) == 0 && !dlog_running() && !dlog_active());
    uint32_t sig = dlog_signature();
    CHECK(clock_set(1796333645U, -300, 1796333645U, now));
    CHECK(dlog_start(8, 0x00, now) && dlog_running() && dlog_signature() != sig);
    unsigned total = 3000;
    for (unsigned i = 0; i < total; i++) {
        if (i % 3U == 0) dlog_dead(1000ULL * i, 4000, 2);
        while (!put_frame(i)) pass();  // the queue takes what the flash can: never lost here
        if (i % 4U == 0) pass();
        if (i == 1500) CHECK(dlog_item(1000ULL * i + 5, 2, 100, 0xDEADBEEFU, 0x12));
    }
    dlog_stop();
    CHECK(!dlog_running() && dlog_last_end() == DLOG_END_STOPPED);
    struct dlog_stats st;
    dlog_stats(&st);
    CHECK(st.frames == total && st.dropped == 0 && st.items == 1 && st.sectors > 10U);
    struct tally t;
    readback(1, &t, true);
    CHECK(t.frames == total && t.bad == 0 && t.items == 1 && t.ends == 1);
    CHECK(t.windows == 1000U && t.dead == 4000U * 1000U && t.gaps > 0);
    if (getenv("DLOG_DUMP")) {  // the whole log as downloaded, for tools/host/declog.py's test
        static uint8_t sec[DF_SECTOR];
        FILE *f = fopen(getenv("DLOG_DUMP"), "wb");
        struct dlog_view dv[DLOG_VIEWS];
        unsigned dn = dlog_list(dv);
        for (uint32_t k = 0; f && dn && k < dv[0].sectors; k++) {
            dlog_read_sector(1, k, sec);
            fwrite(sec, 1, sizeof sec, f);
        }
        if (f) fclose(f);
    }
    CHECK(dlog_list(l) == 1 && l[0].session == 1 && l[0].first == 0 && l[0].proto == 8 && l[0].start == 1796333645U - 300U * 60U);
    CHECK(fd.dlog_touched > 0 && fd_clean_dlog());
    // after a reboot: the same log; the next one numbers on and takes the next sector
    unsigned sectors = l[0].sectors;
    fd_power_cycle();
    boot();
    CHECK(dlog_list(l) == 1 && l[0].session == 1 && l[0].sectors == sectors);
    readback(1, &t, true);
    CHECK(t.frames == total && t.bad == 0);
    CHECK(dlog_start(8, 0, now));
    put_frame(0);
    dlog_stop();
    CHECK(dlog_list(l) == 2 && l[1].session == 2 && l[1].sectors == 1);
    readback(2, &t, true);
    CHECK(t.frames == 1 && t.ends == 1 && t.bad == 0 && fd_clean_dlog());
}

// The time source: stamps of the free-running counter become microseconds since the start, also across its wrap
static uint32_t clk;
static uint32_t clk_fn(void) { return clk; }
static void timing(void) {
    fresh();
    dlog_set_clock(clk_fn);
    clk = 0xFFFFF000U;
    CHECK(dlog_start(8, 0, now));
    clk += 5000U;  // wrapped
    CHECK(dlog_time(clk) == 5000U && dlog_time(clk - 1000U) == 4000U);
    for (int i = 0; i < 100; i++) {
        clk += 40000000U;  // more than the wrap in all, in steps polled often enough
        dlog_poll(now += 10);
    }
    CHECK(dlog_time(clk) == 5000ULL + 100ULL * 40000000ULL);
    dlog_stop();
    dlog_set_clock(fd_us);
}

// The queue is bounded: a burst past it is counted, and the next GAP says so
static void overflow(void) {
    fresh();
    CHECK(dlog_start(8, 0, now));
    unsigned put = 0, lost = 0;
    for (unsigned i = 0; i < 400; i++) {  // no polls: the sector is not even ready
        if (put_frame(i)) put++;
        else lost++;
    }
    CHECK(lost > 0 && put > 50U);
    struct dlog_stats st;
    dlog_stats(&st);
    CHECK(st.dropped == lost);
    run_ms(2000);
    CHECK(put_frame(1000));
    dlog_stop();
    struct tally t;
    readback(1, &t, false);
    CHECK(t.frames == put + 1U && t.gaps == 1);
}

// A log runs until it would meet its own start; the next log takes the oldest sectors
static void full(void) {
    fresh();
    CHECK(dlog_start(8, 0, now));
    unsigned i = 0;
    for (; dlog_running() && i < 100000U; i++) {
        while (dlog_running() && !put_frame(i)) pass();
        if (i % 4U == 0) pass();
    }
    CHECK(!dlog_running() && dlog_last_end() == DLOG_END_FULL);
    struct dlog_view l[DLOG_VIEWS];
    CHECK(dlog_list(l) == 1 && l[0].sectors == DLOG_SECTORS_MAX);
    struct tally t;
    readback(1, &t, true);
    CHECK(t.bad == 0 && t.frames > 1000U);
    unsigned first = t.frames;
    CHECK(dlog_start(8, 0, now));
    for (unsigned k = 0; k < 400; k++) {
        while (!put_frame(k)) pass();
        pass();
    }
    dlog_stop();
    CHECK(dlog_list(l) == 2 && l[0].session == 1 && l[0].first > 0 && l[1].session == 2);
    readback(1, &t, false);
    CHECK(t.frames < first && t.frames > 0);
    fd_power_cycle();
    boot();
    struct dlog_view b[DLOG_VIEWS];
    CHECK(dlog_list(b) == 2 && !memcmp(b, l, sizeof b[0] * 2U) && fd_clean_dlog());
}

// Stale bytes in the area (a torn erase, or anything): the start erases them
// Eight stored logs and a ninth running: the list holds all nine (the screen and SCPI list them while it runs; it was
// the hang of DEC:LOG:STAT? on the scope, 2026-12-20, a list one entry too small)
static void nine(void) {
    fresh();
    for (unsigned k = 0; k < DLOG_LOGS + 1U; k++) {
        CHECK(dlog_start(8, 0, now));
        for (unsigned i = 0; i < 300U; i++) {
            CHECK(put_frame(i));
            if (i % 20U == 19U) run_ms(100);
        }
        if (k < DLOG_LOGS) dlog_stop();
        else run_ms(300);
        struct dlog_view l[DLOG_VIEWS + 1U];
        l[DLOG_VIEWS].session = 0xDEADU;  // a guard past the list's room
        unsigned n = dlog_list(l);
        CHECK(n <= DLOG_VIEWS && l[DLOG_VIEWS].session == 0xDEADU);
        if (k >= DLOG_LOGS) CHECK(n == DLOG_VIEWS);
    }
    dlog_stop();
}

static void stale(void) {
    fresh();
    for (uint32_t a = DF_DLOG_BASE; a < DF_DLOG_BASE + 3U * DF_SECTOR; a += 97) fd_poke(a, 0x12);
    CHECK(dlog_start(8, 0, now));
    for (unsigned i = 0; i < 300; i++) {
        while (!put_frame(i)) pass();
        pass();
    }
    dlog_stop();
    struct tally t;
    readback(1, &t, true);
    CHECK(t.frames == 300U && t.bad == 0 && fd_clean_dlog());
}

// A power cut at step K of a running log: after the reboot every record read is whole and in order, a prefix of what was put
static void cuts(void) {
    for (long k = 0; k < 4000; k += 29) {
        for (int tear = 0; tear < 2; tear++) {
            fresh();
            CHECK(dlog_start(8, 0, now));
            unsigned i = 0;
            for (; i < 150 && !fd.cut; i++) {
                put_frame(i);
                pass();
            }
            fd.tear = tear;
            fd.steps = 0;
            fd.budget = k;
            for (; i < 700 && !fd.cut; i++) {
                put_frame(i);
                pass();
            }
            fd_power_cycle();
            fd.tear = 0;
            boot();
            struct tally t;
            struct dlog_view l[DLOG_VIEWS];
            if (dlog_list(l)) {
                readback(1, &t, true);
                CHECK(t.bad == 0 && t.frames <= i);
            }
            CHECK(dlog_start(8, 0, now));  // a new log works
            for (unsigned m = 0; m < 20; m++) {
                while (!put_frame(m)) pass();
                pass();
            }
            dlog_stop();
            uint32_t s = dlog_list(l) ? l[dlog_list(l) - 1U].session : 0;
            readback(s, &t, true);
            CHECK(t.frames == 20U && t.bad == 0 && fd_clean_dlog());
        }
    }
}

// A chip that will not erase: the log ends failed
static void no_erase(void) {
    fresh();
    fd_poke(DF_DLOG_BASE + 5U, 0);
    fd.protect = true;
    CHECK(dlog_start(8, 0, now));
    run_ms(2000);
    CHECK(!dlog_running() && dlog_last_end() == DLOG_END_FAILED);
    fd.protect = false;
}

static void no_chip(void) {
    fd_reset();
    fd.id[0] = 0xEF;
    df_init(&fd_bus);
    df_open();
    dlog_init();
    CHECK(!dlog_start(8, 0, 0) && !dlog_running());
    run_ms(500);
    CHECK(fd.progs == 0 && fd.erases == 0);
}

int main(void) {
    basic();
    timing();
    overflow();
    full();
    nine();
    stale();
    cuts();
    no_erase();
    no_chip();
    printf(fails ? "test_dlog: %d failures\n" : "test_dlog: all passed\n", fails);
    return fails ? 1 : 0;
}
