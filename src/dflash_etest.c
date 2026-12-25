#include "dflash_etest.h"

#include <string.h>

#include "dataflash.h"
#include "hot.h"

#define PATTERN 256U  // one page programmed
#define PIECE 64U     // bytes read per poll
#define TIMEOUT_US 5000000U

enum phase { P_ERASE1, P_BLANK1, P_PROG, P_READ, P_ERASE2, P_BLANK2, P_END };
enum { S_IDLE, S_RUNNING, S_DONE, S_FAILED };

static struct {
    int state;
    enum phase phase;
    uint32_t at;  // bytes of the sector or pattern checked so far
    uint32_t t0, last;
    bool seen;  // a poll has happened: LAST is valid
    uint32_t erase_us[2], prog_us, polls, max_gap;
    bool verify, blank[2];
    const char *why;
} E;

static uint8_t pat(uint32_t i) { return (uint8_t)(i * 7U + 0x5AU) ^ (uint8_t)(i >> 3); }

static void fail(const char *why) {
    E.state = S_FAILED;
    E.why = why;
}

bool dflash_etest_running(void) { return E.state == S_RUNNING; }

bool dflash_etest_start(void) {
    if (E.state == S_RUNNING) return false;
    memset(&E, 0, sizeof E);
    if (df_info()->state != DF_READY) {
        E.state = S_FAILED;
        E.why = "data flash not ready";
        return false;
    }
    if (df_busy()) {  // the ring's erase: a second one would wait for it
        E.state = S_FAILED;
        E.why = "an erase is running";
        return false;
    }
    E.t0 = df_now_us();
    if (!df_erase_start(DF_TEST_BASE)) {
        E.state = S_FAILED;
        E.why = "erase refused";
        return false;
    }
    E.state = S_RUNNING;
    E.phase = P_ERASE1;
    return true;
}

// A piece of the sector read: false on a byte that is not FF
static bool blank_piece(void) {
    uint8_t b[PIECE];
    df_read(DF_TEST_BASE + E.at, b, sizeof b);
    for (unsigned i = 0; i < sizeof b; i++) {
        if (b[i] != 0xFFU) return false;
    }
    E.at += PIECE;
    return true;
}

static __attribute__((noinline)) void program_and_check(void) {
    uint8_t b[PATTERN];
    for (uint32_t i = 0; i < PATTERN; i++) b[i] = pat(i);
    if (!df_program(DF_TEST_BASE, b, sizeof b)) return fail("program failed");
    E.prog_us = df_info()->last_prog_us;
    df_read(DF_TEST_BASE, b, sizeof b);
    E.verify = true;
    for (uint32_t i = 0; i < PATTERN; i++) E.verify = E.verify && b[i] == pat(i);
    if (!E.verify) return fail("read back differs");
    E.phase = P_ERASE2;
    if (!df_erase_start(DF_TEST_BASE)) fail("second erase refused");
}

static void step(void) {
    uint32_t now = df_now_us();
    if (E.seen && now - E.last > E.max_gap) E.max_gap = now - E.last;
    E.seen = true;
    E.last = now;
    if (now - E.t0 > TIMEOUT_US) return fail("timeout");
    switch (E.phase) {
    case P_ERASE1:
    case P_ERASE2: {
        int k = E.phase == P_ERASE2;
        E.polls++;
        if (df_busy()) return;
        E.erase_us[k] = df_info()->last_erase_us;
        E.at = 0;
        E.phase = k ? P_BLANK2 : P_BLANK1;
        return;
    }
    case P_BLANK1:
    case P_BLANK2: {
        int k = E.phase == P_BLANK2;
        if (!blank_piece()) return fail(k ? "not blank after the second erase" : "not blank after the erase");
        if (E.at < DF_SECTOR) return;
        E.blank[k] = true;
        if (k) {
            E.phase = P_END;
            E.state = S_DONE;
        } else {
            E.phase = P_PROG;
        }
        return;
    }
    case P_PROG: program_and_check(); return;
    default: return;
    }
}

FAST void dflash_etest_poll(void) {
    if (E.state == S_RUNNING) step();
}

static void put(char **p, char *end, const char *s) {
    while (*s && *p < end) *(*p)++ = *s++;
}

static void putu(char **p, char *end, uint32_t v) {
    char t[11];
    unsigned n = 0;
    do {
        t[n++] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v);
    while (n) {
        if (*p < end) *(*p)++ = t[--n];
        else n--;
    }
}

size_t dflash_etest_report(char *buf, size_t cap) {
    if (cap < ETEST_REPORT_MIN) return 0;
    static const char *const names[] = {"idle", "running", "done", "failed"};
    char *p = buf, *end = buf + cap - 1;
    put(&p, end, "state=");
    put(&p, end, names[E.state]);
    if (E.state == S_FAILED) {
        put(&p, end, ",why=");
        put(&p, end, E.why);
    }
    put(&p, end, ",erase_us=");
    putu(&p, end, E.erase_us[0]);
    put(&p, end, "/");
    putu(&p, end, E.erase_us[1]);
    put(&p, end, ",prog_us=");
    putu(&p, end, E.prog_us);
    put(&p, end, ",verify=");
    put(&p, end, E.verify ? "ok" : E.state == S_IDLE ? "-" : "fail");
    put(&p, end, ",blank=");
    put(&p, end, E.blank[0] ? "ok" : "-");
    put(&p, end, "/");
    put(&p, end, E.blank[1] ? "ok" : "-");
    put(&p, end, ",polls=");
    putu(&p, end, E.polls);
    put(&p, end, ",max_gap_us=");
    putu(&p, end, E.max_gap);
    put(&p, end, ",loop=");
    put(&p, end, E.state == S_IDLE ? "-" : E.max_gap <= ETEST_GAP_OK_US ? "ok" : "stalled");
    *p = 0;
    return (size_t)(p - buf);
}
