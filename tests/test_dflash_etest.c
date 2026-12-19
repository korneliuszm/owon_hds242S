// dflash_etest.c (:DEBug:DFLASH:ETEST) on the fake chip: the erase soak of the spare sector runs by polling, reports
// the times, the read-back and how the main loop kept going, writes nowhere else, and fails cleanly.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dataflash.h"
#include "dataflash_policy.h"
#include "dflash_etest.h"
#include "fake_dataflash.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static char rep[256];
static bool has(const char *s) { return strstr(rep, s) != NULL; }
static unsigned num_after(const char *key) {
    const char *p = strstr(rep, key);
    return p ? (unsigned)strtoul(p + strlen(key), NULL, 10) : 0xFFFFFFFFU;
}
static void report(void) { CHECK(dflash_etest_report(rep, sizeof rep) == strlen(rep)); }

static void open_blank(void) {
    fd_reset();
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
}

// A main loop: one pass takes PASS_US, then the poll; until the test ends (or MAX passes)
static void run_loop(uint32_t pass_us, int max) {
    for (int i = 0; i < max && dflash_etest_running(); i++) {
        fd.now_ns += (uint64_t)pass_us * 1000U;
        dflash_etest_poll();
    }
}

static bool sector_blank(void) {
    for (uint32_t i = 0; i < DF_SECTOR; i++) {
        if (fd_mem[DF_TEST_BASE + i] != 0xFF) return false;
    }
    return true;
}

static void normal(void) {
    open_blank();
    unsigned long erases = fd.erases, progs = fd.progs;
    report();
    CHECK(has("state=idle"));
    CHECK(dflash_etest_start() && dflash_etest_running());
    CHECK(!dflash_etest_start());  // one at a time
    run_loop(1000, 5000);
    CHECK(!dflash_etest_running());
    report();
    printf("  %s\n", rep);
    CHECK(has("state=done") && has("verify=ok") && has("blank=ok/ok") && has("loop=ok"));
    CHECK(num_after("erase_us=") >= 45000U && num_after("erase_us=") < 47000U);
    CHECK(num_after("prog_us=") >= 700U && num_after("prog_us=") < 800U);
    CHECK(num_after("polls=") >= 80U);        // two 45 ms erases polled once a millisecond
    CHECK(num_after("max_gap_us=") < 3000U);  // never a wait for an erase
    CHECK(fd.erases == erases + 2 && fd.progs == progs + 1);
    CHECK(fd.erase_count[DF_TEST_BASE / DF_SECTOR] == 2 && sector_blank());
    CHECK(fd.violations == 0 && fd_clean());
    CHECK(fd.erase_count[DF_SUPER_BASE / DF_SECTOR] == 0);  // the superblock and the ring are left alone
    for (uint32_t s = DF_RING_BASE / DF_SECTOR; s < DF_RING_END / DF_SECTOR; s++) CHECK(fd.erase_count[s] == 0);
    // it can run again, and a run that is over leaves the report as it was
    CHECK(dflash_etest_start());
    run_loop(1000, 5000);
    report();
    CHECK(has("state=done") && fd.erase_count[DF_TEST_BASE / DF_SECTOR] == 4);
}

// A loop that stalls (a pass of 12 ms: a blocking wait somewhere) shows in the gap and the verdict
static void stalled(void) {
    open_blank();
    CHECK(dflash_etest_start());
    run_loop(12000, 1000);
    report();
    CHECK(has("state=done") && has("loop=stalled") && num_after("max_gap_us=") >= 12000U);
}

static void refused(void) {
    open_blank();
    fd.protect = true;  // a chip that ignores program and erase: not blank cannot be seen (it was blank), the program fails
    CHECK(dflash_etest_start());
    run_loop(1000, 5000);
    report();
    CHECK(has("state=failed") && has("why=program failed") && has("loop="));
    CHECK(sector_blank());
    fd.protect = false;

    fd_reset();
    df_init(&fd_bus);
    fd.id[0] = 0x11;  // the wrong chip: never opened for writing
    CHECK(df_open() == DF_WRONG_ID);
    CHECK(!dflash_etest_start());
    report();
    CHECK(has("state=failed") && has("why=data flash not ready"));
    CHECK(fd.erases == 0 && fd.progs == 0);

    open_blank();  // an erase running (the ring's): not started on top of it
    CHECK(df_erase_start(DF_RING_BASE));
    CHECK(!dflash_etest_start());
    report();
    CHECK(has("why=an erase is running"));
    while (df_busy()) {
    }
    CHECK(dflash_etest_start());  // and a failed start does not block the next one
    run_loop(1000, 5000);
    report();
    CHECK(has("state=done"));
}

// A chip that stores a flipped bit: the read-back catches it
static void lying_chip(void) {
    open_blank();
    fd.corrupt_prog = 1;
    CHECK(fd.progs == 0 || df_info()->progs > 0);
    fd.progs = 0;  // the superblock program of the open is not counted
    CHECK(dflash_etest_start());
    run_loop(1000, 5000);
    report();
    CHECK(has("state=failed") && (has("why=program failed") || has("why=read back differs")));
}

// Power cut at every step of a run: whatever the sector holds, a new run starts with an erase and ends blank
static void cuts(void) {
    for (long n = 1; n < 60; n += 3) {
        open_blank();
        fd.budget = n;
        CHECK(dflash_etest_start() || fd.cut);
        run_loop(1000, 2000);
        fd_power_cycle();
        df_init(&fd_bus);
        CHECK(df_open() == DF_READY);
        CHECK(dflash_etest_start());
        run_loop(1000, 5000);
        report();
        CHECK(has("state=done") && sector_blank());
        CHECK(fd_clean());
    }
}

int main(void) {
    normal();
    stalled();
    refused();
    lying_chip();
    cuts();
    printf("%s\n", fails ? "dflash_etest: FAILED" : "dflash_etest: OK");
    return fails != 0;
}
