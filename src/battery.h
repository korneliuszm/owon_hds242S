// Battery voltage on PC5 (ADC0 channel 15, inserted rank 0, set up by Owon's bootloader as stock uses it).
#ifndef BATTERY_H
#define BATTERY_H

#include <stdbool.h>
#include <stdint.h>

// PB0 as the charger input: stock reads it with a pull-up (08041AFC returns 1 when it is low), shows a bolt on the
// icon and forces the level to 0 while it is low. Checked on the scope 2026-11-30 (low on USB charging, high off USB);
// -DBATTERY_PB0=OFF compiles it out.
#ifndef BATTERY_PB0_ENABLE
#define BATTERY_PB0_ENABLE 1
#endif
#define BATTERY_CHARGE_OFFSET_MV 90  // the reading sits 82-97 mV above the cell while charging (2026-11-30)
#define BATTERY_CHARGE_ENTER_MS 500U  // PB0 low this long: charging
#define BATTERY_CHARGE_LEAVE_MS 50U   // PB0 high this long: not charging, at once, or the offset hides the drop

void battery_init(void);
void battery_poll(uint32_t now_ms);  // call from the main loop; one conversion per call at most
int battery_mv(void);                // averaged cell voltage, -1 before the first average
int battery_raw(void);               // averaged ADC counts, -1 before the first average
int battery_percent(void);           // 0-100 from a Li-ion curve, -1 unknown
// PC3 (ch13), averaged as the battery: a board temperature beside a part that heats (stock's "tempertur", raw; docs/re/
// bringup-notes.md section 9). Not a cold junction. -1 before the first average
int battery_pc3_raw(void);
// The MCU's own temperature sensor (ch16): BATTERY_AVG_N readings added up, 0 before the first average. It shows the
// MCU's die, and V25 differs from chip to chip by up to 45 degC (User Manual Rev 3.5 12.4.11): use differences
#define BATTERY_AVG_N 64
#define BATTERY_MCU_V25_MV 1405    // typical values, datasheet Rev 3.5 table 4-30
#define BATTERY_MCU_SLOPE_UV 4500  // a degree, falling as it warms
uint32_t battery_mcu_sum(void);

bool battery_charging(void);         // PB0 low (debounced); always false unless BATTERY_PB0_ENABLE

// Pure helpers, host-tested
struct battery_charge {
    bool charging, pending;  // pending: the pin differs from `charging` since `since`
    uint32_t since;
};
// Feeds one pin sample (true = PB0 low); returns true when `charging` changed
bool battery_charge_update(struct battery_charge *c, bool pb0_low, uint32_t now_ms);
int battery_mv_uncharged(int mv, bool charging);  // the reading less the charging offset, 0 at least
int battery_counts_to_mv(int counts);
int battery_mv_to_percent(int mv);
int battery_mcu_tenths(uint32_t sum);  // battery_mcu_sum() in tenths of a degC

#endif
