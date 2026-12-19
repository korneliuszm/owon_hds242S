// The bridge's clock sync (bridge/main/clocksync.h) against the scope's real :SYSTem:CLOCk:SYNC? (clock_scpi.c, clock.c,
// scpi.c): the newer setting wins either way, a bridge or scope without a time takes the other's, the reply is captured
// up to its line end and the bytes after it go on, and replies that are not the sync's are refused.
#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "clock_scpi.h"
#include "clockrate.h"
#include "clocksync.h"
#include "scpi.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint32_t ms;
uint32_t board_millis(void) { return ms; }

// The bridge's side in RAM: its time (seconds), offset and stamp
static struct {
    uint32_t utc, stamp;
    int tz;
} br;

// One sync: the bridge's command through the scope's parser, the reply back through the capture; true if adopted
static bool sync_once(void) {
    char cmd[64], line[SCPI_LINE_MAX + 1], reply[128];
    int n = clocksync_cmd(cmd, sizeof cmd, br.utc, br.tz, br.stamp);
    CHECK(n > 0 && cmd[n - 1] == '\n');
    memcpy(line, cmd, (size_t)n - 1U);
    scpi_out_t out = {.buf = reply, .cap = sizeof reply};
    CHECK(scpi_execute(line, (size_t)n - 1U, &out));
    if (!out.len || reply[out.len - 1U] != '\n') reply[out.len++] = '\n';
    memcpy(reply + out.len, "next", 4);  // a following reply's bytes: left to forward
    struct clocksync_rx rx = {.len = 0};
    size_t used = 0;
    CHECK(clocksync_rx(&rx, (const uint8_t *)reply, out.len + 4U, &used) && used == out.len);
    uint32_t u, s;
    int tz;
    if (!clocksync_take(rx.line, br.stamp, &u, &tz, &s)) return false;
    br.utc = u;
    br.tz = tz;
    br.stamp = s;
    return true;
}

int main(void) {
    scpi_init("SER", "0.15.0");
    clock_scpi_register();
    ms = 5000;

    // neither has a time: nothing changes
    CHECK(!sync_once() && br.stamp == 0 && !clock_valid());

    // a host set the scope (over USB): the bridge takes it, time and offset
    CHECK(clock_set(1796333645U, -300, 1796333645U, ms));
    ms += 10000;
    CHECK(sync_once() && br.utc == 1796333655U && br.tz == -300 && br.stamp == 1796333645U);

    // the scope restarts without a time: the bridge's (run on in deep sleep) goes to it
    clock_set(CLOCK_MIN_UTC, 0, 0, ms);  // stamp 0: as good as none for a sync
    br.utc += 3600U;
    CHECK(clock_sync(0, 0, 0, ms) == false);
    CHECK(sync_once() && clock_utc(ms) == br.utc && clock_tz() == -300 && clock_stamp() == 1796333645U);

    // a newer setting on the bridge's side wins; an older one gives way to the scope's
    br.stamp = 1796400000U;
    br.utc = 1796400000U;
    br.tz = 60;
    CHECK(sync_once() && clock_stamp() == 1796400000U && clock_tz() == 60 && clock_utc(ms) == 1796400000U);
    br.stamp = 1796300000U;
    br.utc = 1796300000U;
    CHECK(sync_once() && br.stamp == 1796400000U && br.utc == 1796400000U && br.tz == 60);

    // other lines are no sync reply
    uint32_t u, s;
    int tz;
    CHECK(!clocksync_take("error", 0, &u, &tz, &s) && !clocksync_take("0,0,0", 0, &u, &tz, &s));
    CHECK(!clocksync_take("1796400000,60,1796400000x", 0, &u, &tz, &s));
    CHECK(!clocksync_take("1796400000,900,1796400000", 0, &u, &tz, &s));
    CHECK(clocksync_take("1796400000,-60,1796400000", 0, &u, &tz, &s) && tz == -60);

    // a line in pieces, with CR: complete only at its end
    struct clocksync_rx rx = {.len = 0};
    size_t used;
    CHECK(!clocksync_rx(&rx, (const uint8_t *)"17964", 5, &used) && used == 5);
    CHECK(clocksync_rx(&rx, (const uint8_t *)"00000,0,1\r\nX", 12, &used) && used == 11 && !strcmp(rx.line, "1796400000,0,1"));

    // The deep-sleep rate (clockrate.h): 2026-12-03's night, 6.1 h off and 341 s ahead (1.55 %); learned once, the next
    // night's sleep comes out right; a short sleep or a wild error teaches nothing
    struct clockrate cr = {0, 0};
    const int64_t night = 21960, raw = night * 101550 / 100000;  // true seconds, and the clock's
    CHECK(clockrate_fix_us(&cr, raw * 1000000) == 0);
    cr.slept_s = (uint32_t)raw;
    CHECK(clockrate_learn(&cr, raw - night) && cr.ppm > 15450 && cr.ppm < 15550 && cr.slept_s == 0);
    int64_t fixed = raw * 1000000 - clockrate_fix_us(&cr, raw * 1000000);
    CHECK(fixed > night * 1000000 - 1000000 && fixed < night * 1000000 + 1000000);
    cr.slept_s = (uint32_t)raw;
    int32_t before = cr.ppm;
    CHECK(!clockrate_learn(&cr, 0) && cr.ppm == before);  // corrected right: no change
    cr.slept_s = (uint32_t)raw;
    CHECK(clockrate_learn(&cr, -110) && cr.ppm < before - 4000 && cr.ppm > before - 6000);  // 0.5 % slower: follows
    cr.slept_s = 3600;
    before = cr.ppm;
    CHECK(!clockrate_learn(&cr, 300) && cr.ppm == before && cr.slept_s == 0);
    cr.slept_s = (uint32_t)raw;
    CHECK(!clockrate_learn(&cr, 5000) && cr.ppm == before);  // a wrong host time, not a rate
    CHECK(clockrate_fix_us(&cr, -5) == 0);

    printf(fails ? "test_clocksync: %d failures\n" : "test_clocksync: all passed\n", fails);
    return fails ? 1 : 0;
}
