// The settings ring on the data flash: settings_log.c over dataflash.c over the fake NOR chip. Records across page
// boundaries, wrap-around and wear, erases done ahead of need, records of old and new lengths, the two-newest-units
// scan against a walk of every unit, and a power cut at every step of every kind of write.
// Argument "full": also the scatter tear model with more seeds and more start states (slow).
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>

#include "dataflash.h"
#include "ring_util.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

static bool full;

static void boot(void) {
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
}

static void fresh_chip(void) {
    fd_reset();
    boot();
}

static bool save_n(uint32_t n) {
    uint8_t p[SLOG_MAX];
    mkpay(p, pay_len(n), n);
    return slog_write(df_ring(), 1, p, (uint16_t)pay_len(n));
}

// The newest record's number, -1 if none; checks its length and filler too
static long newest_n(void) {
    uint8_t p[SLOG_MAX], want[SLOG_MAX];
    uint16_t len;
    if (!slog_read_any(df_ring(), 1, p, sizeof p, &len)) return -1;
    uint32_t n = p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    mkpay(want, pay_len(n), n);
    CHECK(len == pay_len(n) && memcmp(p, want, len) == 0);
    return (long)n;
}

static void basics(void) {
    fresh_chip();
    CHECK(newest_n() == -1);
    CHECK(!slog_write_erases(df_ring(), 128));
    for (uint32_t n = 1; n <= 80; n++) {  // 144-byte records: the second crosses a 256-byte page, 28 fill a sector
        CHECK(save_n(n));
        CHECK(newest_n() == (long)n);
    }
    CHECK(memcmp(fd_mem + DF_RING_BASE, "OSST", 4) == 0);
    CHECK(memcmp(fd_mem + DF_RING_BASE + DF_SECTOR, "OSST", 4) == 0);  // the 28th record was the last that fit
    CHECK(fd.erases == 0 && df_info()->errors == 0);  // 80 records into a blank ring: no erase at all
    CHECK(brute_newest() == 80);
    CHECK(fd_clean());
    boot();  // another boot reads the same
    CHECK(newest_n() == 80);
}

// Many records, 3 s apart as the lazy save spaces them: the ring wraps over and over, wear is level, a save never
// waits for an erase (the next sector was erased right after the sector before it filled), nothing else is touched
static void wrap(void) {
    fresh_chip();
    unsigned busy = 0;
    uint32_t total = 2500;
    for (uint32_t n = 1; n <= total; n++) {
        uint8_t p[SLOG_MAX];
        mkpay(p, pay_len(n), n);
        enum slog_result r = slog_try_write(df_ring(), 1, p, (uint16_t)pay_len(n));
        while (r == SLOG_BUSY) {
            busy++;
            r = slog_try_write(df_ring(), 1, p, (uint16_t)pay_len(n));
        }
        CHECK(r == SLOG_OK);
        if (r != SLOG_OK) return;
        if (n % 97 == 0 || n > total - 3) CHECK(newest_n() == (long)n);
        for (int ms = 0; ms < 60; ms++) {  // the main loop polls the busy bit each pass: the erase time is measured
            fd.now_ns += 1000000ULL;
            df_busy();
        }
        fd.now_ns += 3000000000ULL;
    }
    CHECK(newest_n() == (long)total && brute_newest() == (long)total);
    CHECK(busy == 0);
    unsigned lo = 1000000, hi = 0, sum = 0;
    for (uint32_t u = 0; u < DF_RING_UNITS; u++) {
        unsigned e = fd.erase_count[DF_RING_BASE / DF_SECTOR + u];
        lo = e < lo ? e : lo;
        hi = e > hi ? e : hi;
        sum += e;
    }
    CHECK(hi - lo <= 1);
    CHECK(sum >= 46 && sum <= 90);  // about 34 records a sector (the lengths vary), the first 16 sectors are blank
    CHECK(fd.erase_count[DF_SUPER_BASE / DF_SECTOR] == 0);
    CHECK(fd_clean());
    CHECK(df_info()->max_erase_us >= 45000 && df_info()->max_erase_us < 46500);

    // back to back: a save may find the next sector still erasing and is told so, never blocked
    fresh_chip();
    unsigned changes = 0;
    busy = 0;
    for (uint32_t n = 1; n <= 700; n++) {
        uint8_t p[SLOG_MAX];
        mkpay(p, 128, n);
        enum slog_result r = slog_try_write(df_ring(), 1, p, 128);
        if (r == SLOG_BUSY) busy++;
        while (r == SLOG_BUSY) r = slog_try_write(df_ring(), 1, p, 128);
        CHECK(r == SLOG_OK);
        if (n % 28 == 1) changes++;
    }
    CHECK(busy <= changes && fd.violations == 0);
}

// Records of the lengths builds have written (48, 112, 120, 128) and shorter or odd ones read back whole
static void lengths(void) {
    fresh_chip();
    unsigned lens[] = {48, 112, 120, 128, 1, 3, 4, 5, 47, 127, 12, 120, 144, 256, 257, 511, SLOG_MAX - 1, SLOG_MAX};
    for (unsigned i = 0; i < sizeof lens / sizeof lens[0]; i++) {
        uint8_t p[SLOG_MAX], q[SLOG_MAX];
        for (unsigned k = 0; k < lens[i]; k++) p[k] = (uint8_t)(i * 29U + k);
        CHECK(slog_write(df_ring(), 1, p, (uint16_t)lens[i]));
        uint16_t ver, len;
        uint32_t crc;
        CHECK(slog_newest_sum(df_ring(), &ver, &len, &crc) && ver == 1 && len == lens[i] && crc == crc32(0, p, len));
        CHECK(slog_newest_len(df_ring(), 1) == lens[i]);
        CHECK(slog_read(df_ring(), 1, q, (uint16_t)lens[i]) && memcmp(p, q, lens[i]) == 0);
        uint16_t got = 0;
        CHECK(slog_read_any(df_ring(), 1, q, 16, &got) && got == lens[i] && memcmp(p, q, lens[i] < 16 ? lens[i] : 16) == 0);
    }
    uint8_t big[SLOG_MAX + 1] = {0};
    CHECK(!slog_write(df_ring(), 1, big, sizeof big));
    CHECK(fd_clean());
}

// One damage at a time (a torn record, a half-erased sector, a flipped byte, a blank sector): the scan that reads only
// the two newest sectors finds what a walk of all sixteen finds. One ring is grown step by step; at each stop a damaged
// copy is tested and the ring put back.
static uint8_t snap[DF_RING_END - DF_RAW_BASE];

static void newest_two(void) {
    unsigned seed = 7;
    unsigned rounds = full ? 400 : 100;
    uint32_t count = 0;
    fresh_chip();
    for (unsigned round = 0; round < rounds; round++) {
        uint32_t target = (uint32_t)(round + 1U) * 700U / rounds + 1U;  // 7 saves a round: every position in a sector
        while (count < target) CHECK(save_n(++count));
        memcpy(snap, fd_mem + DF_RAW_BASE, sizeof snap);
        for (int variant = 0; variant < 2; variant++) {
            uint32_t u = (uint32_t)rand_r(&seed) % DF_RING_UNITS;
            if (variant) u = (uint32_t)((count / 30U) % DF_RING_UNITS);  // near the newest sector
            uint8_t *m = fd_mem + DF_RING_BASE + u * DF_SECTOR;
            fd_dirty[DF_RING_BASE / DF_SECTOR + u] = 1;
            switch (rand_r(&seed) % 5U) {
            case 0: memset(m, 0xFF, DF_SECTOR); break;                                   // a blank sector
            case 1: m[(uint32_t)rand_r(&seed) % DF_SECTOR] ^= (uint8_t)(1U << (rand_r(&seed) % 8U)); break;  // one bit
            case 2:                                                                         // a half-erased sector
                for (uint32_t i = 0; i < DF_SECTOR / 2; i++) m[i] |= (uint8_t)rand_r(&seed);
                break;
            case 3: memset(m, 0, 40); break;                                              // a wiped head
            default:  // forty scattered bytes of the first kilobyte gone
                for (int i = 0; i < 40; i++) m[(uint32_t)rand_r(&seed) % 1024U] = 0;
                break;
            }
            long want = brute_newest();
            boot();
            CHECK(newest_n() == want);
            if (want >= 0) CHECK(save_n((uint32_t)want + 1000U) && newest_n() == want + 1000);  // and the ring takes a record
            memcpy(fd_mem + DF_RAW_BASE, snap, sizeof snap);
            for (uint32_t s2 = DF_RAW_BASE / DF_SECTOR; s2 < DF_RING_END / DF_SECTOR; s2++) fd_dirty[s2] = 1;
        }
    }
}

// A power cut at every step of one more save, from start states with the active sector empty, part full, one record
// short of full, full, and with a sector erase due (sector 15 just filled: the ahead-erase of sector 0 starts after
// it). Afterwards the old or the new record reads back and the ring goes on working. Torn bytes and chunks both ways.
static void cut_saves(void) {
    uint32_t starts_fast[] = {0, 1, 28, 29, 447, 448, 476};
    uint32_t starts_full[] = {0, 1, 2, 3, 26, 27, 28, 29, 30, 55, 56, 57, 111, 112, 113, 446, 447, 448, 449, 450, 475, 476, 477, 478, 600};
    const uint32_t *starts = full ? starts_full : starts_fast;
    unsigned nstart = full ? sizeof starts_full / sizeof starts_full[0] : sizeof starts_fast / sizeof starts_fast[0];
    int seeds = full ? 3 : 1;
    long cases = 0;
    for (unsigned si = 0; si < nstart; si++) {
        fresh_chip();
        for (uint32_t n = 1; n <= starts[si]; n++) CHECK(save_n(n));
        memcpy(snap, fd_mem + DF_RAW_BASE, sizeof snap);
        for (int tear = 0; tear < 2; tear++) {
            for (int sd = 0; sd < (tear ? seeds : 1); sd++) {
                for (long k = 0;; k++) {
                    fd_reset();
                    memcpy(fd_mem + DF_RAW_BASE, snap, sizeof snap);
                    for (uint32_t s = DF_RAW_BASE / DF_SECTOR; s < DF_RING_END / DF_SECTOR; s++) fd_dirty[s] = 1;
                    fd.tear = tear;
                    fd.seed = 1U + (unsigned)(sd * 7919 + k);
                    boot();
                    uint32_t old = starts[si], now = old + 1;
                    fd.budget = k;
                    bool ok = save_n(now);
                    bool was_cut = fd.cut;
                    fd_power_cycle();
                    boot();
                    long got = newest_n();
                    if (!was_cut) CHECK(ok && got == (long)now);
                    if (old == 0) CHECK(got == -1 || got == (long)now);
                    else CHECK(got == (long)old || got == (long)now);
                    if (!(old == 0 ? (got == -1 || got == (long)now) : (got == (long)old || got == (long)now))) {
                        printf("  start %u tear %d seed %d: cut after %ld steps read %ld\n", old, tear, sd, k, got);
                    }
                    CHECK(brute_newest() == got);
                    // the ring keeps working: three more records, the last read back
                    for (uint32_t j = 1; j <= 3; j++) CHECK(save_n(now + j));
                    CHECK(newest_n() == (long)(now + 3));
                    CHECK(fd_clean());
                    cases++;
                    if (!was_cut) break;
                }
            }
        }
    }
    CHECK(cases > 700);
}

int main(int argc, char **argv) {
    full = argc > 1 && strcmp(argv[1], "full") == 0;
    clock_t t = clock();
#define RUN(f) (f(), (void)(getenv("TIMING") && printf("%s %ld ms\n", #f, (long)((clock() - t) / (CLOCKS_PER_SEC / 1000)))), t = clock())
    RUN(basics);
    RUN(wrap);
    RUN(lengths);
    RUN(newest_two);
    RUN(cut_saves);
    printf("%s\n", fails ? "dataflash_store: FAILED" : "dataflash_store: OK");
    return fails != 0;
}
