// clock.c: the calendar against the C library's gmtime over 2026-2105, the ms clock's wrap, the sync's newer-stamp rule
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "clock.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static void calendar(void) {
    for (uint32_t s = CLOCK_MIN_UTC; s < 4260000000U; s += 86400U * 3U + 3727U) {
        time_t tt = (time_t)s;
        struct tm g;
        gmtime_r(&tt, &g);
        struct clock_tm t;
        clock_civil(s, &t);
        if (t.year != g.tm_year + 1900 || t.mon != g.tm_mon + 1 || t.day != g.tm_mday || t.hour != g.tm_hour ||
            t.min != g.tm_min || t.sec != g.tm_sec) {
            printf("FAIL civil %u\n", s);
            fails++;
            return;
        }
        uint32_t back;
        CHECK(clock_from_civil(&t, &back) && back == s);
    }
    struct clock_tm bad = {2026, 2, 29, 0, 0, 0};
    uint32_t x;
    CHECK(!clock_from_civil(&bad, &x));
    bad = (struct clock_tm){2028, 2, 29, 23, 59, 59};
    CHECK(clock_from_civil(&bad, &x));
    bad = (struct clock_tm){2025, 12, 31, 0, 0, 0};
    CHECK(!clock_from_civil(&bad, &x));
    bad = (struct clock_tm){2026, 13, 1, 0, 0, 0};
    CHECK(!clock_from_civil(&bad, &x));
    char b[20];
    clock_text(b, 1796333645U);  // 2026-12-03 21:34:05 UTC
    CHECK(strcmp(b, "2026-12-03 21:34:05") == 0);
    clock_text(b, 0);
    CHECK(strcmp(b, "0000-00-00 00:00:00") == 0);
    CHECK(clock_fat_date(1796333645U) == ((2026 - 1980) << 9 | 12 << 5 | 3));
    CHECK(clock_fat_time(1796333645U) == (21 << 11 | 34 << 5 | 2));
    CHECK(clock_local(1796333645U, -300) == 1796333645U - 18000U);
}

static void running(void) {
    CHECK(!clock_valid() && clock_utc(5) == 0 && clock_stamp() == 0);
    CHECK(!clock_set(CLOCK_MIN_UTC - 1U, 0, 1, 0));
    CHECK(!clock_set(CLOCK_MIN_UTC, 15 * 60, 1, 0));
    // set just before the ms clock wraps, carried across it with polls
    uint32_t t0 = 0xFFFFFFFFU - 10000U;
    CHECK(clock_set(1796333645U, 60, 1796333645U, t0));
    uint32_t now = t0;
    for (int i = 0; i < 100; i++) {
        now += 37000U;
        clock_poll(now);
    }
    CHECK(clock_utc(now) == 1796333645U + 3700U);
    CHECK(clock_tz() == 60);
    // the sync: an older or equal stamp changes nothing, a newer one wins, none (0) never does
    CHECK(!clock_sync(1800000000U, 0, 1796333645U, now));
    CHECK(!clock_sync(1800000000U, 0, 0, now));
    CHECK(clock_utc(now) == 1796333645U + 3700U);
    CHECK(clock_sync(1800000000U, -120, 1799990000U, now) && clock_utc(now + 2500U) == 1800000002U);
    CHECK(clock_stamp() == 1799990000U && clock_tz() == -120);
    CHECK(clock_set_tz(330) && clock_tz() == 330 && !clock_set_tz(-15 * 60));
    char b[CLOCK_NOW_TEXT];
    CHECK(clock_now_text(b, now) && strcmp(b, "2027-01-15 13:30:00 UTC+5:30") == 0);
    CHECK(clock_set_tz(-600) && clock_now_text(b, now) && strcmp(b, "2027-01-14 22:00:00 UTC-10") == 0);
    CHECK(clock_set_tz(0) && clock_now_text(b, now) && strcmp(b, "2027-01-15 08:00:00 UTC") == 0);
}

int main(void) {
    calendar();
    running();
    printf(fails ? "test_clock: %d failures\n" : "test_clock: all passed\n", fails);
    return fails ? 1 : 0;
}
