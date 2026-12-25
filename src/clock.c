#include "clock.h"

#include <string.h>

#include "hot.h"

static struct {
    bool valid;
    uint32_t base_utc, base_ms, stamp;
    int16_t tz;
} C;

bool clock_set(uint32_t utc, int tz_min, uint32_t stamp, uint32_t now_ms) {
    if (utc < CLOCK_MIN_UTC || tz_min < -CLOCK_TZ_MAX || tz_min > CLOCK_TZ_MAX) return false;
    C.valid = true;
    C.base_utc = utc;
    C.base_ms = now_ms;
    C.tz = (int16_t)tz_min;
    C.stamp = stamp;
    return true;
}

bool clock_set_tz(int tz_min) {
    if (tz_min < -CLOCK_TZ_MAX || tz_min > CLOCK_TZ_MAX) return false;
    C.tz = (int16_t)tz_min;
    return true;
}

bool clock_valid(void) { return C.valid; }
uint32_t clock_utc(uint32_t now_ms) { return C.valid ? C.base_utc + (now_ms - C.base_ms) / 1000U : 0U; }
int clock_tz(void) { return C.tz; }
uint32_t clock_stamp(void) { return C.valid ? C.stamp : 0U; }

void clock_poll(uint32_t now_ms) {
    uint32_t s = (now_ms - C.base_ms) / 1000U;
    if (!C.valid || s < 3600U) return;
    C.base_utc += s;
    C.base_ms += s * 1000U;
}

bool clock_sync(uint32_t utc, int tz_min, uint32_t stamp, uint32_t now_ms) {
    if (stamp == 0 || (C.valid && stamp <= C.stamp)) return false;
    return clock_set(utc, tz_min, stamp, now_ms);
}

// Days since 1970-01-01 and back (H. Hinnant's civil calendar algorithms, for years from 1970)
void clock_civil(uint32_t secs, struct clock_tm *t) {
    uint32_t z = secs / 86400U + 719468U, rem = secs % 86400U;
    uint32_t era = z / 146097U, doe = z - era * 146097U;
    uint32_t yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U), mp = (5U * doy + 2U) / 153U;
    uint32_t m = mp < 10U ? mp + 3U : mp - 9U;
    t->year = (uint16_t)(yoe + era * 400U + (m <= 2U));
    t->mon = (uint8_t)m;
    t->day = (uint8_t)(doy - (153U * mp + 2U) / 5U + 1U);
    t->hour = (uint8_t)(rem / 3600U);
    t->min = (uint8_t)(rem / 60U % 60U);
    t->sec = (uint8_t)(rem % 60U);
}

static bool leap(uint32_t y) { return (y % 4U == 0 && y % 100U != 0) || y % 400U == 0; }

SLOW bool clock_from_civil(const struct clock_tm *t, uint32_t *secs) {
    static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (t->year < 2026U || t->year > 2105U || t->mon < 1U || t->mon > 12U || t->day < 1U || t->hour > 23U ||
        t->min > 59U || t->sec > 59U) {
        return false;
    }
    if (t->day > mdays[t->mon - 1U] + (t->mon == 2U && leap(t->year))) return false;
    uint32_t y = t->year - (t->mon <= 2U), era = y / 400U, yoe = y - era * 400U;
    uint32_t doy = (153U * (t->mon > 2U ? t->mon - 3U : t->mon + 9U) + 2U) / 5U + t->day - 1U;
    uint32_t days = era * 146097U + yoe * 365U + yoe / 4U - yoe / 100U + doy - 719468U;
    *secs = days * 86400U + t->hour * 3600U + t->min * 60U + t->sec;
    return true;
}

uint32_t clock_local(uint32_t utc, int tz_min) { return (uint32_t)((int64_t)utc + (int64_t)tz_min * 60); }
uint32_t clock_local_now(uint32_t now_ms) { return C.valid ? clock_local(clock_utc(now_ms), C.tz) : 0U; }

static void two(char *p, unsigned v) {
    p[0] = (char)('0' + v / 10U % 10U);
    p[1] = (char)('0' + v % 10U);
}

void clock_text(char out[20], uint32_t secs) {
    if (secs == 0) {
        memcpy(out, "0000-00-00 00:00:00", 20);
        return;
    }
    struct clock_tm t;
    clock_civil(secs, &t);
    memcpy(out, "0000-00-00 00:00:00", 20);
    two(out, t.year / 100U);
    two(out + 2, t.year % 100U);
    two(out + 5, t.mon);
    two(out + 8, t.day);
    two(out + 11, t.hour);
    two(out + 14, t.min);
    two(out + 17, t.sec);
}

bool clock_now_text(char out[CLOCK_NOW_TEXT], uint32_t now_ms) {
    out[0] = 0;
    if (!C.valid) return false;
    int a = C.tz < 0 ? -C.tz : C.tz;
    clock_text(out, clock_local_now(now_ms));
    char *p = out + 19;
    memcpy(p, " UTC", 4);
    p += 4;
    if (C.tz) {
        *p++ = C.tz < 0 ? '-' : '+';
        if (a / 60 >= 10) *p++ = (char)('0' + a / 600);
        *p++ = (char)('0' + a / 60 % 10);
        if (a % 60) {
            *p++ = ':';
            two(p, (unsigned)(a % 60));
            p += 2;
        }
    }
    *p = 0;
    return true;
}

uint16_t clock_fat_date(uint32_t local) {
    struct clock_tm t;
    clock_civil(local, &t);
    return (uint16_t)((t.year - 1980U) << 9 | (unsigned)t.mon << 5 | t.day);
}

uint16_t clock_fat_time(uint32_t local) {
    struct clock_tm t;
    clock_civil(local, &t);
    return (uint16_t)((unsigned)t.hour << 11 | (unsigned)t.min << 5 | t.sec / 2U);
}
