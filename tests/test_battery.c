// Host test for battery.c's pure helpers: counts to mV (measured scale) and mV to percent.
#include <stdio.h>

#include "battery.h"

static int fails;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                              \
        }                                                         \
    } while (0)

int main(void) {
    CHECK(battery_counts_to_mv(3488) == 4161);  // measured 4.166 V off the charger (bring-up notes)
    CHECK(battery_counts_to_mv(3481) == 4152);  // measured 4.158 V
    CHECK(battery_counts_to_mv(3081) == 3659);  // run-down: meter 3.662 V at the cell when the scope switched off
    CHECK(battery_counts_to_mv(3166) == 3764);  // run-down: meter 3.762 V
    CHECK(battery_counts_to_mv(0) == 0);
    CHECK(battery_mv_to_percent(3000) == 0);
    CHECK(battery_mv_to_percent(3610) == 0);  // our power-off
    CHECK(battery_mv_to_percent(3655) == 2);
    CHECK(battery_mv_to_percent(4180) == 100);
    CHECK(battery_mv_to_percent(4300) == 100);
    CHECK(battery_mv_to_percent(3800) == 20);
    CHECK(battery_mv_to_percent(3850) == 30);
    int prev = 0;
    for (int mv = 3000; mv <= 4300; mv++) {  // monotonic, within 0-100
        int p = battery_mv_to_percent(mv);
        CHECK(p >= prev && p <= 100);
        prev = p;
    }
    // The charger input (off in the firmware until PB0 is checked): the offset and the debounce
    CHECK(battery_mv_uncharged(4300, false) == 4300);
    CHECK(battery_mv_uncharged(4300, true) == 4300 - BATTERY_CHARGE_OFFSET_MV);
    CHECK(battery_mv_uncharged(60, true) == 0);
    CHECK(battery_mv_uncharged(0, true) == 0);
    struct battery_charge c = {0};
    CHECK(!battery_charge_update(&c, false, 0) && !c.charging && !c.pending);
    CHECK(!battery_charge_update(&c, true, 1000) && !c.charging && c.pending);  // low: starts counting
    CHECK(!battery_charge_update(&c, true, 1400) && !c.charging);
    CHECK(battery_charge_update(&c, true, 1500) && c.charging && !c.pending);   // 500 ms low: charging
    CHECK(!battery_charge_update(&c, true, 1600) && c.charging);
    CHECK(!battery_charge_update(&c, false, 2000) && c.charging && c.pending);  // a blip high ...
    CHECK(!battery_charge_update(&c, true, 2010) && c.charging && !c.pending);  // ... forgotten
    CHECK(!battery_charge_update(&c, false, 3000) && c.pending);
    CHECK(!battery_charge_update(&c, false, 3049) && c.charging);
    CHECK(battery_charge_update(&c, false, 3050) && !c.charging);  // leaving is fast: the offset must not hide a drop
    c.pending = false;
    c.charging = false;
    CHECK(!battery_charge_update(&c, true, 0xFFFFFF00U) && c.pending);  // the tick counter wraps
    CHECK(battery_charge_update(&c, true, 0x200U) && c.charging);  // 0x300 ms after 0xFFFFFF00: enough
    printf("battery: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
