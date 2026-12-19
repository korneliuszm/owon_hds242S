// wake.c: when a meter reading counts as activity (Wake on measurement)
#include <stdio.h>

#include "wake.h"

static int checks, fails;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                     \
        }                                                                \
    } while (0)

int main(void) {
    struct wake_meter w = {0};
    CHECK(!wake_meter_moved(&w, 0, "20V", false, 500, true) && w.armed);  // the first reading: a baseline only
    CHECK(!wake_meter_moved(&w, 0, "20V", false, 599, true));            // 9.9 % of full scale: quiet
    CHECK(wake_meter_moved(&w, 0, "20V", false, 600, true));             // a tenth: activity
    CHECK(!wake_meter_moved(&w, 0, "20V", false, 650, true));            // the reference moved to 600
    CHECK(wake_meter_moved(&w, 0, "20V", false, 500, true));             // down a tenth counts too
    CHECK(wake_meter_moved(&w, 0, "20V", false, 400, true));             // a drift counts once each tenth
    CHECK(wake_meter_moved(&w, 0, "20V", false, 250, true) && !wake_meter_moved(&w, 0, "20V", false, 300, true));
    CHECK(wake_meter_moved(&w, 0, "20V", false, -50, true));             // across zero: signed

    // another range: autorange followed a move, activity; the new range is the baseline
    CHECK(wake_meter_moved(&w, 0, "200V", false, 900, true));
    CHECK(!wake_meter_moved(&w, 0, "200V", false, 950, true));
    // another function or relative state: a new baseline, no activity
    CHECK(!wake_meter_moved(&w, 1, "200V", false, 100, true));
    CHECK(!wake_meter_moved(&w, 1, "200V", true, 500, true));
    CHECK(wake_meter_moved(&w, 1, "200V", true, 700, true));

    // not usable (OL, hold, mV): the baseline goes, the next usable reading is a baseline again
    CHECK(!wake_meter_moved(&w, 1, "200V", true, 0, false) && !w.armed);
    CHECK(!wake_meter_moved(&w, 1, "200V", true, 999, true));
    CHECK(!wake_meter_moved(&w, 1, NULL, true, 0, true) && !w.armed);  // no range: continuity, the diode
    printf("wake: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
