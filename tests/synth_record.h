// A made-up calibration record that cal_check accepts, for tests of the parts that need one (no unit's values)
#ifndef SYNTH_RECORD_H
#define SYNTH_RECORD_H

#include <stdint.h>
#include <string.h>

#define SYNTH_POS_A 0x4400  // the position DAC at -75 and +75 counts: 24 units a count on every range
#define SYNTH_POS_B 0x35F0
#define SYNTH_TRIM 0x3C5  // not 1: the trimmed sample is cut to 8 bits, and a gain off 1 spreads the cuts, as a unit's does
#define SYNTH_GEN_0V 0x1B03  // reg 56 at 0 V: midway between the two offset points, not the nominal code

static inline void synth_put16(uint8_t *r, unsigned off, unsigned v) {
    r[off] = (uint8_t)v;
    r[off + 1] = (uint8_t)(v >> 8);
}

static inline void synth_record(uint8_t *r, size_t len) {
    memset(r, 0, len);
    memcpy(r, "HDS2", 4);
    memcpy(r + 0x3C, "HDS2-42-2S_1", 12);
    for (unsigned k = 0; k < 10; k++) {
        synth_put16(r, 0x282 + 2 * k, SYNTH_TRIM);
        synth_put16(r, 0x2A2 + 2 * k, SYNTH_TRIM);
        for (unsigned ch = 0; ch < 2; ch++) {
            synth_put16(r, 0x202 + 0x20 * ch + 2 * k, SYNTH_POS_A);
            synth_put16(r, 0x242 + 0x20 * ch + 2 * k, SYNTH_POS_B);
        }
    }
    synth_put16(r, 0x46A, 1);  // one generator range: 20 mV to 6 V
    synth_put16(r, 0x46C, 0x0A8C);
    synth_put16(r, 0x476, 20), synth_put16(r, 0x478, 200);
    synth_put16(r, 0x47A, 6000), synth_put16(r, 0x47C, 60000);
    synth_put16(r, 0x4A0, 0x10000 - 500), synth_put16(r, 0x4A2, 0xFFFF);  // -500 mV, then +500 mV
    synth_put16(r, 0x4A4, 0x1E4E);
    synth_put16(r, 0x4A8, 500), synth_put16(r, 0x4AC, 0x17B7);
}

#endif
