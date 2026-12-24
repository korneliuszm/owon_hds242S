// The timed pulse's high and low time (gen.h's GEN_TIMED): a number and the unit it was given in, so the screen shows
// it back as entered.
#ifndef GENTIME_H
#define GENTIME_H

#include <stdbool.h>
#include <stdint.h>

enum { GENTIME_US, GENTIME_MS, GENTIME_S, GENTIME_UNITS };

struct gentime {
    uint32_t milli;  // thousandths of the unit
    uint32_t unit;   // GENTIME_*; 32 bits, so two copies compare with memcmp
};

#define GENTIME_MILLI_MAX 9999999U  // 9999.999: seven digits, up to 2 h 46 min 40 s in seconds
#define GENTIME_NS_MIN 1000U        // 1 us: the edges take 80 ns

static inline uint64_t gentime_ns(struct gentime t) {
    return (uint64_t)t.milli * (t.unit == GENTIME_S ? 1000000U : t.unit == GENTIME_MS ? 1000U : 1U);
}

static inline uint32_t gentime_milli_min(uint32_t unit) { return unit == GENTIME_US ? GENTIME_NS_MIN : 1U; }

static inline bool gentime_ok(struct gentime t) {
    return t.unit < GENTIME_UNITS && t.milli >= gentime_milli_min(t.unit) && t.milli <= GENTIME_MILLI_MAX;
}

#endif
