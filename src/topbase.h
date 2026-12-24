// Top and base of a trace as a Keysight 4000X defines them: the most common value of its upper and of its lower part, from
// a histogram of its values; a part without a clear level (a sine, a triangle, noise) gives its extreme. Hardware-free,
// tests/test_topbase.c; docs/gateware-firmware.md "Amplitude".
#ifndef TOPBASE_H
#define TOPBASE_H

#include <stdbool.h>
#include <stdint.h>

#define TOPBASE_MIN_SWING 35  // counts: under 1.4 divisions a level and the peaks of noise look alike

struct topbase {
    float top, base;             // counts
    bool clear_top, clear_base;  // a level; else the extreme
};

// HIST: how often each count -128..127 occurred (saturating at 65535)
void topbase(const uint16_t hist[256], struct topbase *t);

#endif
