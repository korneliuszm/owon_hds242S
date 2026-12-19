// The bridge's deep-sleep rate correction (docs/bridge-ota.md "Clock"): its slow clock runs off by a steady share while
// the scope is off; learned when a host sets the time, from the error and the deep sleep since the last setting, and taken
// off each deep sleep at wake. Header-only: tests/test_clocksync.c.
#ifndef CLOCKRATE_H
#define CLOCKRATE_H

#include <stdbool.h>
#include <stdint.h>

#define CLOCKRATE_MIN_SLEPT_S 7200  // learn over 2 h of deep sleep at least: the error is read to about 1 s
#define CLOCKRATE_MAX_PPM 100000    // 10 %: past it something else went wrong (a host's wrong time), learn nothing

struct clockrate {
  int32_t ppm;       // how fast the clock runs in deep sleep, in parts per million (+: ahead)
  uint32_t slept_s;  // deep sleep since a host last set the time, by the clock (uncorrected)
};

// Microseconds to take off a deep sleep that lasted RAW_US by the clock: raw = true x (1 + ppm/1e6)
static inline int64_t clockrate_fix_us(const struct clockrate *r, int64_t raw_us) {
  if (raw_us <= 0) return 0;
  return raw_us * r->ppm / (1000000 + (int64_t)r->ppm);
}

// A host set the time; ERROR_S: our clock minus the host's then (with the correction applied). The deep sleep since the
// last setting gives the rate: true sleep = corrected sleep - error. True if the rate changed. Starts a new interval.
static inline bool clockrate_learn(struct clockrate *r, int64_t error_s) {
  int64_t raw = r->slept_s;
  r->slept_s = 0;
  if (raw < CLOCKRATE_MIN_SLEPT_S) return false;
  int64_t corrected = raw * 1000000 / (1000000 + (int64_t)r->ppm), real = corrected - error_s;
  if (real <= 0) return false;
  int64_t ppm = raw * 1000000 / real - 1000000;
  if (ppm > CLOCKRATE_MAX_PPM || ppm < -CLOCKRATE_MAX_PPM || ppm == r->ppm) return false;
  r->ppm = (int32_t)ppm;
  return true;
}

#endif
