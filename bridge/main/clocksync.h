// The bridge's clock sync with the scope (docs/bridge-ota.md "Clock"): the one command the bridge sends of its own,
// :SYSTem:CLOCk:SYNC? <utc>,<offset min>,<stamp>, only while no BLE host is connected; the scope keeps the newer
// setting and replies with its time, which the bridge takes in and never forwards. Header-only: tests/test_clocksync.c.
#ifndef CLOCKSYNC_H
#define CLOCKSYNC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define CLOCKSYNC_LINE 48

// The command for our time (STAMP 0: none, sent as 0,0,0); its length
static inline int clocksync_cmd(char *out, size_t cap, uint32_t utc, int tz_min, uint32_t stamp) {
  if (!stamp) utc = 0, tz_min = 0;
  return snprintf(out, cap, ":SYST:CLOC:SYNC? %lu,%d,%lu\n", (unsigned long)utc, tz_min, (unsigned long)stamp);
}

// The reply line (no line end): true with the scope's time if it has one (stamp not 0) as new as ours or newer
static inline bool clocksync_take(const char *line, uint32_t our_stamp, uint32_t *utc, int *tz_min, uint32_t *stamp) {
  unsigned long long u = 0, s = 0;
  int tz = 0;
  char end = 0;
  if (sscanf(line, "%llu,%d,%llu%c", &u, &tz, &s, &end) != 3) return false;
  if (s == 0 || s < our_stamp || u < 1767225600ULL || u > 0xFFFFFFFFULL || s > 0xFFFFFFFFULL) return false;
  if (tz < -14 * 60 || tz > 14 * 60) return false;
  *utc = (uint32_t)u;
  *tz_min = tz;
  *stamp = (uint32_t)s;
  return true;
}

// Bytes from the scope while a reply is awaited: they go into LINE until the line end, which ends the capture (true:
// LINE is complete). *USED: the bytes taken; the rest after them go on as usual.
struct clocksync_rx {
  char line[CLOCKSYNC_LINE];
  size_t len;
};
static inline bool clocksync_rx(struct clocksync_rx *r, const uint8_t *b, size_t n, size_t *used) {
  for (size_t i = 0; i < n; i++) {
    char c = (char)b[i];
    if (c == '\n') {
      r->line[r->len] = 0;
      *used = i + 1;
      return true;
    }
    if (c != '\r' && r->len + 1 < sizeof r->line) r->line[r->len++] = c;
  }
  *used = n;
  return false;
}

#endif
