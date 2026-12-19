// Wall time. Nothing keeps time while the scope is off (PC14/PC15, the only LSE pins, are key-matrix lines: no 32 kHz
// crystal), so it is set over SCPI: by host tools when they connect, and by the BLE bridge, whose clock runs on in deep
// sleep, when the scope starts and when a BLE host leaves (:SYSTem:CLOCk:SYNC). Carried on by the ms clock meanwhile.
// Hardware-free (tests/test_clock.c); docs/internals.md "Clock".
#ifndef CLOCK_H
#define CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#define CLOCK_MIN_UTC 1767225600U  // 2026-01-01 00:00:00 UTC: anything earlier is no time
#define CLOCK_TZ_MAX (14 * 60)     // minutes east of UTC, -CLOCK_TZ_MAX to CLOCK_TZ_MAX

struct clock_tm {
    uint16_t year;
    uint8_t mon, day, hour, min, sec;  // month and day from 1
};

// UTC seconds, minutes east of UTC, and STAMP: the UTC at which a host set this time (the newer setting wins a sync).
// False (nothing changed) for a time before CLOCK_MIN_UTC or an offset out of range.
bool clock_set(uint32_t utc, int tz_min, uint32_t stamp, uint32_t now_ms);
bool clock_set_tz(int tz_min);
bool clock_valid(void);
uint32_t clock_utc(uint32_t now_ms);  // 0: not set
int clock_tz(void);
uint32_t clock_stamp(void);  // 0: not set
void clock_poll(uint32_t now_ms);  // now and then (every main-loop pass): keeps the base within the ms clock's wrap

// The bridge's sync: its time, offset and stamp (0: it has none); the newer stamp is kept. True if this one changed.
bool clock_sync(uint32_t utc, int tz_min, uint32_t stamp, uint32_t now_ms);

void clock_civil(uint32_t secs, struct clock_tm *t);  // seconds since 1970 (local ones for local time) to a date
bool clock_from_civil(const struct clock_tm *t, uint32_t *secs);  // and back; false for a date before 2026 or invalid
uint32_t clock_local(uint32_t utc, int tz_min);  // UTC to local seconds
uint32_t clock_local_now(uint32_t now_ms);       // local seconds now; 0 while no time is set
// "2026-12-03 21:14:05" (19 characters and a terminating zero); "0000-00-00 00:00:00" for SECS 0
void clock_text(char out[20], uint32_t secs);
// "2026-12-03 21:14:05 UTC+5:30" (local, its offset; "UTC" alone at 0); false and "" while no time is set
#define CLOCK_NOW_TEXT 30U
bool clock_now_text(char out[CLOCK_NOW_TEXT], uint32_t now_ms);
uint16_t clock_fat_date(uint32_t local);  // FAT directory date and time of local seconds
uint16_t clock_fat_time(uint32_t local);

#endif
