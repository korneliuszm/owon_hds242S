// The meter's battery test (F4): a single AA cell on the volts jacks, judged by its voltage without a load. A view of
// DC V: it selects nothing itself. Hardware-free; the picture is ui/meter_screen.c's.
#ifndef BATTEST_H
#define BATTEST_H

#include <stdbool.h>
#include <stdint.h>

// Whole millivolts at the cell. An alkaline cell without a load: about 1.6 V new, 1.3 V nearly used, 1.1 V empty
#define BATTEST_MIN_MV 200    // closer to zero than this: nothing connected (or a cell with nothing left at all)
#define BATTEST_LOW_MV 1100   // flat below it
#define BATTEST_GOOD_MV 1350  // good from it on
#define BATTEST_MAX_MV 1900   // from it on no single cell (a new lithium AA has 1.8 V)
#define BATTEST_HYST_MV 10    // a state is left this far past its limit, so the last digit doesn't make it flicker
#define BATTEST_STEADY_MV 50  // two readings in a row within this change the state: a contact being made doesn't
#define BATTEST_BAR_0_MV 900  // the bar's ends: the voltage's place between them, not the charge
#define BATTEST_BAR_100_MV 1500

enum battest_state { BATTEST_WAIT, BATTEST_FLAT, BATTEST_LOW, BATTEST_GOOD, BATTEST_HIGH, BATTEST_REVERSED };

struct battest {
    uint8_t state;     // enum battest_state shown
    uint8_t cand;      // the last reading's
    bool have;         // CAND and LAST_MV are of a reading
    int32_t mv;        // the voltage shown with the state; 0 while waiting
    int32_t last_mv;
};

void battest_reset(struct battest *b);  // waiting, nothing seen
void battest_feed(struct battest *b, float volts, bool ol);  // one fresh reading; OL is past any cell
int battest_percent(int32_t mv);  // the bar, 5-100 in steps of 5

#endif
