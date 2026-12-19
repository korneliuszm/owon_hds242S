// mlog.c (the meter logs in the data flash) on the fake chip: rows at the interval across sector edges, the sector ahead
// erased and never waited for, the logs found again after a reboot, several logs and the 21st dropping the oldest, a log
// full and the next one taking the oldest's first sectors, stale bytes in the area, a power cut at every step (the log
// ends at a whole row), and no write outside the logs' area.
#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "dataflash.h"
#include "fake_dataflash.h"
#include "logcsv.h"
#include "mlog.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint32_t now;  // ms
static struct mlog_sample smp;

static float value_at(uint32_t t) { return (float)(t % 977U) * 0.25f - 100.0f; }

// One main-loop pass of 10 ms: the sample follows the clock, so each row's value tells when it was taken
static void pass(void) {
    now += 10;
    fd.now_ns += 10000000ULL;
    smp.have = true;
    smp.ol = false;
    smp.func = (enum meter_func)(now / 1000U % 13U);
    smp.value = value_at(now / 1000U);
    mlog_poll(now, &smp);
}

static void run_ms(uint32_t ms) {
    for (uint32_t t = 0; t < ms && !fd.cut; t += 10) pass();
}

// Coarser passes for the long runs: 250 ms
static void run_coarse(uint32_t ms) {
    for (uint32_t t = 0; t < ms && !fd.cut; t += 250) {
        now += 250;
        fd.now_ns += 250000000ULL;
        smp.have = true;
        smp.value = value_at(now / 1000U);
        mlog_poll(now, &smp);
    }
}

static void boot(void) {
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    mlog_init();
}

static void fresh(void) {
    fd_reset();
    now = 0;
    boot();
}

// Every row of the stored log as the clock and sample above make it: times rising, the value of its second
static bool rows_ok(uint32_t *n) {
    struct mlog_view v;
    mlog_view(&v);
    *n = v.rows;
    uint32_t last = 0;
    for (uint32_t i = 0; i < v.rows; i++) {
        uint32_t t;
        enum meter_func f;
        float x;
        if (!mlog_row(v.session, i, &t, &f, &x) || (i > 0 && t <= last) || x != x || f > METER_FUNC_COUNT) {
            printf("  row %u of %u: time %u after %u, function %d\n", (unsigned)i, (unsigned)v.rows, (unsigned)t, (unsigned)last, (int)f);
            return false;
        }
        last = t;
    }
    return true;
}

static void basic(void) {
    fresh();
    struct mlog_view v;
    mlog_view(&v);
    CHECK(v.session == 0 && v.rows == 0 && !mlog_running() && !mlog_active());
    uint32_t sig = mlog_signature();
    CHECK(clock_set(1796333645U, -300, 1796333645U, now));  // its start time, local, in every tag
    CHECK(mlog_start(0, now) && mlog_running() && mlog_signature() != sig);
    uint32_t t0 = now;
    run_ms(1200U * 1000U + 100U);  // 1201 rows: four sectors begun
    mlog_view(&v);
    CHECK(v.rows == 1201U && v.interval == 0 && v.start == 1796333645U - 300U * 60U);
    uint32_t t, t_prev = 0;
    enum meter_func f;
    float x;
    for (uint32_t i = 0; i < v.rows; i += 1) {
        CHECK(mlog_row(v.session, i, &t, &f, &x));
        if (i > 0) CHECK(t - t_prev == 10U);  // one second apart: no drift
        t_prev = t;
        uint32_t e = i % MLOG_ROWS_PER_SECTOR;
        if (i == 0 || e == 0 || e == MLOG_ROWS_PER_SECTOR - 1U || i == 1200) {  // the rows around each sector edge
            uint32_t at = t0 + t * 100U;  // when it was taken; its sample came from that pass
            CHECK(f == (enum meter_func)(at / 1000U % 13U) && x == value_at(at / 1000U));
        }
    }
    CHECK(!mlog_row(v.session, v.rows, &t, &f, &x) && !mlog_row(v.session + 1U, 0, &t, &f, &x));
    CHECK(fd.mlog_touched > 0 && fd_clean_mlog() && fd.violations == 0);
    sig = mlog_signature();
    run_ms(5000);
    CHECK(mlog_signature() == sig);  // rows do not change it
    mlog_stop();
    CHECK(!mlog_running() && mlog_last_end() == MLOG_END_STOPPED && mlog_signature() != sig);
    mlog_view(&v);
    uint32_t rows = v.rows, session = v.session;
    run_ms(5000);
    mlog_view(&v);
    CHECK(v.rows == rows);  // stopped: no more rows

    // after a reboot: the same log
    fd_power_cycle();
    boot();
    mlog_view(&v);
    CHECK(v.session == session && v.rows == rows && !mlog_running() && v.start == 1796333645U - 18000U);
    uint32_t n;
    CHECK(rows_ok(&n) && n == rows);

    // a second log after it: both kept, the newer found after a reboot as well
    CHECK(mlog_start(2, now));  // every 5 s
    CHECK(mlog_row(session, 0, &t, &f, &x));
    run_ms(300U * 5000U);
    mlog_stop();
    mlog_view(&v);
    CHECK(v.session == session + 1U && v.interval == 2 && v.rows >= 299U && v.rows <= 301U && v.first == 0);
    uint32_t rows2 = v.rows;
    fd_power_cycle();
    boot();
    mlog_view(&v);
    CHECK(v.session == session + 1U && v.rows == rows2 && v.interval == 2 && rows_ok(&n) && fd_clean_mlog());
    struct mlog_view l[MLOG_LOGS];
    CHECK(mlog_list(l) == 2 && l[0].session == session && l[0].rows == rows && l[0].interval == 0 && l[1].rows == rows2);
}

// Up to 20 logs: a 21st drops the oldest; a log stopped before its first row is not kept; all found after a reboot
static void many(void) {
    fresh();
    struct mlog_view l[MLOG_LOGS];
    CHECK(mlog_start(0, now));
    mlog_stop();  // no row yet: not kept
    CHECK(mlog_list(l) == 0);
    for (unsigned k = 0; k < MLOG_LOGS + 3U; k++) {
        CHECK(mlog_start(k % MLOG_INTERVALS == 0 ? 0 : 1, now));
        run_ms(1000U * (3U + k));
        mlog_stop();
    }
    unsigned n = mlog_list(l);
    CHECK(n == MLOG_LOGS);
    for (unsigned k = 0; k < n; k++) {
        CHECK(l[k].session == 5U + k && l[k].first == 0 && l[k].rows > 0);  // sessions 1 (empty), 2-4 dropped
        if (k) CHECK(l[k].session > l[k - 1U].session);
    }
    uint32_t t;
    enum meter_func f;
    float x;
    CHECK(!mlog_row(4, 0, &t, &f, &x) && mlog_row(5, 0, &t, &f, &x));
    fd_power_cycle();
    boot();
    struct mlog_view b[MLOG_LOGS];
    CHECK(mlog_list(b) == n && !memcmp(b, l, sizeof l));
    CHECK(mlog_start(0, now));  // numbering goes on from the newest
    run_ms(2000);
    struct mlog_view v;
    mlog_view(&v);
    CHECK(v.session == 5U + MLOG_LOGS && mlog_list(l) == MLOG_LOGS && l[0].session == 6U && fd_clean_mlog());
}

// A log ending exactly at a sector's end, over a longer old one: the next sector was erased ahead, so the old rows
// after it never join the new log
static void edge(void) {
    fresh();
    CHECK(mlog_start(0, now));
    run_ms(2000U * 1000U);
    mlog_stop();
    CHECK(mlog_start(0, now));
    while (1) {
        struct mlog_view v;
        mlog_view(&v);
        if (v.rows == MLOG_ROWS_PER_SECTOR) break;
        pass();
    }
    mlog_stop();
    run_ms(1000);  // the erase ahead finishes
    fd_power_cycle();
    boot();
    struct mlog_view v;
    mlog_view(&v);
    CHECK(v.rows == MLOG_ROWS_PER_SECTOR);
}

// Stale bytes in the area (a torn erase, or anything): the start erases them, the rows are right
static void stale(void) {
    fresh();
    for (uint32_t a = DF_MLOG_BASE; a < DF_MLOG_BASE + 3U * DF_SECTOR; a += 97) fd_poke(a, 0x12);
    CHECK(mlog_start(0, now));
    run_ms(10U * 1000U);
    uint32_t n;
    CHECK(rows_ok(&n) && n == 10U && fd_clean_mlog());
    // samples without a reading and over range
    smp.have = false;
    mlog_poll(now + 2000U, &smp);
    smp.have = true;
    smp.ol = true;
    mlog_poll(now + 3000U, &smp);
    struct mlog_view v;
    mlog_view(&v);
    uint32_t t;
    enum meter_func f;
    float x;
    CHECK(v.rows == 12U && mlog_row(v.session, 10, &t, &f, &x) && x == LOGCSV_NONE);
    CHECK(mlog_row(v.session, 11, &t, &f, &x) && x == LOGCSV_OL);
}

// Late passes (a long stall): one row, then the interval again, no burst
static void late(void) {
    fresh();
    CHECK(mlog_start(0, now));
    run_ms(3000);
    struct mlog_view v;
    mlog_view(&v);
    uint32_t before = v.rows;
    now += 10000;
    fd.now_ns += 10000000000ULL;
    run_ms(20);
    mlog_view(&v);
    CHECK(v.rows == before + 1U);
    run_ms(990);
    mlog_view(&v);
    CHECK(v.rows == before + 2U);

    // the ms clock wrapping (49.7 days) does not touch the log's time
    fresh();
    now = 0xFFFFFFFFU - 5000U;
    CHECK(mlog_start(0, now));
    run_ms(12000);
    uint32_t n;
    mlog_view(&v);
    CHECK(rows_ok(&n) && n >= 11U && v.rows == n);
    uint32_t t;
    enum meter_func f;
    float x;
    CHECK(mlog_row(v.session, n - 1U, &t, &f, &x) && t >= 100U && t < 130U);
}

// Rows a second apart until the log ends or LIMIT rows
static void run_rows(uint32_t limit) {
    struct mlog_view v;
    for (uint32_t i = 0; i < limit + 100U && mlog_running(); i++) {
        mlog_view(&v);
        if (v.rows >= limit) break;
        now += 1000;
        fd.now_ns += 1000000000ULL;
        mlog_poll(now, &smp);
        mlog_poll(now + 1U, &smp);  // a second pass for the erase ahead
    }
}

// The whole ring: a log ends full (every sector but the small log's before it) and stays found after a reboot; the next
// log takes the small one and the full one's first three sectors (one erased ahead; its rows from there on stay,
// numbered from its start), a third the rest of it
static void full(void) {
    fresh();
    CHECK(mlog_start(0, now));  // an older one, after the boot
    run_rows(50);
    mlog_stop();
    CHECK(mlog_start(0, now));
    run_rows(MLOG_ROWS_MAX);
    struct mlog_view v;
    mlog_view(&v);
    uint32_t big = v.session;
    CHECK(!mlog_running() && mlog_last_end() == MLOG_END_FULL && v.rows == MLOG_ROWS_MAX);
    struct mlog_view l[MLOG_LOGS];
    CHECK(mlog_list(l) == 2 && l[1].session == big && l[0].rows == 50U);  // the small one's sector is left
    fd_power_cycle();
    boot();
    mlog_view(&v);
    CHECK(v.rows == MLOG_ROWS_MAX && fd_clean_mlog());
    uint32_t sig = mlog_signature();
    CHECK(mlog_start(0, now));
    run_rows(1000);  // three sectors and one erased ahead: the small log and three of the full log's go
    mlog_stop();
    CHECK(mlog_list(l) == 2 && l[0].session == big && l[1].rows == 1000U && mlog_signature() != sig);
    CHECK(l[0].first == 3U * MLOG_ROWS_PER_SECTOR && l[0].rows == MLOG_ROWS_MAX - 3U * MLOG_ROWS_PER_SECTOR);
    uint32_t t = 0, t_end = 0;
    enum meter_func f;
    float x;
    CHECK(!mlog_row(big, 0, &t, &f, &x) && !mlog_row(big, l[0].first - 1U, &t, &f, &x));
    CHECK(mlog_row(big, l[0].first, &t, &f, &x) && mlog_row(big, MLOG_ROWS_MAX - 1U, &t_end, &f, &x));
    CHECK(t_end - t == 10U * (MLOG_ROWS_MAX - 1U - l[0].first));  // a second apart: the times kept from its start
    fd_power_cycle();
    boot();
    struct mlog_view b[MLOG_LOGS];
    CHECK(mlog_list(b) == 2 && !memcmp(b, l, sizeof b[0] * 2U) && fd_clean_mlog());
    CHECK(mlog_start(0, now));
    run_rows(MLOG_ROWS_MAX);  // a full log again: the old full one goes entirely
    CHECK(mlog_list(l) == 2 && l[0].session == big + 1U && l[1].rows == MLOG_ROWS_MAX);
    CHECK(l[0].first > 0 && l[0].first + l[0].rows == 1000U && fd_clean_mlog());
}

// A power cut at step K of a running log: after the reboot every row is whole and in order, at most the one cut lost
static void cuts(void) {
    for (long k = 0; k < 6000; k += 37) {
        for (int tear = 0; tear < 2; tear++) {
            fresh();
            CHECK(mlog_start(0, now));
            run_coarse(500U * 1000U);
            fd.tear = tear;
            fd.steps = 0;
            fd.budget = k;
            run_coarse(600U * 1000U);  // a sector edge and its erase ahead within reach
            struct mlog_view v;
            mlog_view(&v);
            uint32_t written = v.rows;
            fd_power_cycle();
            fd.tear = 0;
            boot();
            uint32_t n;
            CHECK(rows_ok(&n));
            CHECK(n + 1U >= written && n <= written + 1U);
            CHECK(mlog_start(0, now));  // a new log works
            run_ms(5000);
            CHECK(rows_ok(&n) && n == 5U && fd_clean_mlog());
        }
    }
}

// A chip that will not erase: the log ends failed, nothing else written
static void no_erase(void) {
    fresh();
    fd_poke(DF_MLOG_BASE + 5U, 0);
    fd.protect = true;
    CHECK(mlog_start(0, now));
    run_ms(2000);
    CHECK(!mlog_running() && mlog_last_end() == MLOG_END_FAILED);
    fd.protect = false;
}

// Without a ready chip it refuses to start and touches nothing
static void no_chip(void) {
    fd_reset();
    fd.id[0] = 0xEF;
    df_init(&fd_bus);
    df_open();
    mlog_init();
    CHECK(!mlog_start(0, 0) && !mlog_running());
    run_ms(2000);
    CHECK(fd.progs == 0 && fd.erases == 0);
}

int main(void) {
    basic();
    many();
    edge();
    stale();
    late();
    full();
    cuts();
    no_erase();
    no_chip();
    printf(fails ? "test_mlog: %d failures\n" : "test_mlog: all passed\n", fails);
    return fails ? 1 : 0;
}
