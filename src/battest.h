// The meter's battery test (Settings > Battery test): what a battery on the volts jacks is, and how full, judged by its voltage without a
// load. A view of DC V: it selects nothing itself. Hardware-free; the picture is ui/meter_screen.c's.
#ifndef BATTEST_H
#define BATTEST_H

#include <stdbool.h>
#include <stdint.h>

#define BATTEST_MIN_MV 200   // closer to zero than this: nothing connected (or a cell with nothing left at all)
#define BATTEST_HYST_MV 10   // a band is left this far past its limit, for each cell in series: the last digit doesn't make it flicker
// What shows changes once the voltage has stayed within STEADY_MV (each cell) for STEADY_MS: the meter's reading climbs to a
// battery's voltage over a good part of a second, 30 frames each, and showed a good AA as empty on the way (2026-12-24)
#define BATTEST_STEADY_MV 30
#define BATTEST_STEADY_MS 500U

// UNSURE: a battery's voltage that fits none or two of the kinds, so no verdict. HIGH: past every pack known here
enum battest_state { BATTEST_WAIT, BATTEST_FLAT, BATTEST_LOW, BATTEST_GOOD, BATTEST_UNSURE, BATTEST_HIGH, BATTEST_REVERSED };

struct battest {
    uint8_t band;      // what shows: a band of battest.c's table, or its REVERSED
    bool have;         // the window below has begun
    int32_t mv;        // the voltage shown with it; 0 while waiting
    int32_t anchor;    // the steady window's first reading, and when it came
    uint32_t since;
};

void battest_reset(struct battest *b);  // waiting, nothing seen
void battest_feed(struct battest *b, float volts, bool ol, uint32_t now);  // one fresh reading at NOW ms; OL is past any battery
enum battest_state battest_state(const struct battest *b);
const char *battest_kind(const struct battest *b);  // "AA / AAA", "Li-ion 18650", ...; "" when unknown
int battest_percent(const struct battest *b);  // the bar, 5-100 in steps of 5: the voltage's place, not the charge

#endif
