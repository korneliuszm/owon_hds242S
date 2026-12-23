// Backlight level, dim and auto-off after inactivity, and the low-battery watch
// (docs/user-guide.md "Power and battery"). The dim counts keys only; auto-off also command lines over USB or USART0.
#ifndef POWERMGR_H
#define POWERMGR_H

#include <stdbool.h>
#include <stdint.h>

// Thresholds at the cell terminals (battery.c's scale, checked against the meter on the cell; ~0.1 V high while
// charging). Stock (table 0) warns at 3.73 V and switches off at 3.51 V on this scale; the board's own cut-out is
// unmeasured. Ours 50 mV below the first run-down's (owner, 2026-11-30): confirm at the next run-down.
#define PM_BATT_WARN_MV 3750    // red icon and a one-time toast below this
#define PM_BATT_CLEAR_MV 3800   // the icon turns back above this
#define PM_BATT_REARM_MV 3850   // the toast comes again only after the reading has been above this
#define PM_BATT_CRIT_MV 3610    // below this for PM_BATT_CRIT_MS: "Battery low" and a clean power-off
#define PM_BATT_CRIT_HYST_MV 15 // the 10 s count restarts only once the reading is this far back above (±3 mV jitter)
#define PM_BATT_CRIT_MS 10000U
#define PM_BATT_SAVE_PCT 5        // at or below: backlight at half the set level's duty (owner, 2026-11-30)
#define PM_BATT_SAVE_CLEAR_PCT 8  // back to the set level above this (charging, or a recovering reading)

#define PM_DIM_DUTY 60U   // the dimmed backlight, of 1000: stock's formula at level 0; how dim it looks is unchecked
#define PM_DIM_CHOICES 6  // "Dim after" (menu_scope.c): Never, 30 s, 1, 5, 10, 30 min; the core keeps four (settings_dim)
#define PM_OFF_CHOICES 4  // "Auto off": Never, 10 min, 30 min, 1 h
#define PM_HOLD_MS 1000U  // the power key held this long switches off (OpenOSC's hold_ms; the loader's is its own)

enum pm_event { PM_NONE, PM_BATTERY_WARN, PM_AUTO_OFF, PM_BATTERY_OFF };

void powermgr_init(uint32_t now);
void powermgr_frame_shown(void);  // the first frame is out: the backlight comes on (dark from lcd_init until then)
void powermgr_light_again(void);  // the backlight as it should be, after the FPGA lost its registers
void powermgr_activity(uint32_t now);  // a key's hold, repeat or injection: both clocks again, wakes a dimmed screen
bool powermgr_key(uint32_t now);       // a key press: true when it only woke the dimmed screen (drop the key)
// Backlight off for good: the power key's hold has completed and the shutdown finishes unseen. There is no way back
// (a shutdown, once committed, is never refused); nothing relights it, activity included.
void powermgr_blank(void);
void powermgr_set_brightness(int level);  // 1-10, stock's backlight formula; applied unless dimmed
int powermgr_brightness(void);
void powermgr_set_dim(int choice);
int powermgr_dim(void);
void powermgr_set_wake(int choice);  // System > Wake on: enum wake_on (wake.h)
int powermgr_wake(void);
void powermgr_set_autooff(int choice);
int powermgr_autooff(void);
bool powermgr_battery_low(void);  // below the warning threshold: the screens show the battery red
// Every main-loop pass. KEEP_ON (USB configured, generator output on, the meter log running) holds auto-off back; dim still applies.
enum pm_event powermgr_poll(uint32_t now, int battery_mv, bool keep_on);

#endif
