#include "powermgr.h"

#include "wake.h"

#include "battery.h"
#include "lcd.h"
#include "log.h"
#include "uart_scpi.h"
#include "scpi.h"

#define DIM_DUTY PM_DIM_DUTY

static const uint32_t dim_ms[PM_DIM_CHOICES] = {0, 30000U, 60000U, 300000U, 600000U, 1800000U};
static const uint32_t off_ms[PM_OFF_CHOICES] = {0, 600000U, 1800000U, 3600000U};

static int level = 5;  // lcd_init's duty 300 is about 5
static int dim_i, off_i, wake_i;  // wake_i: enum wake_on (modes.c counts the measured events)
static bool dimmed, low, warned, crit, saving, blanked, shown;  // shown: the first frame is on the panel
static uint32_t active_at, idle_since, crit_since, lines_seen;

// Stock's 08031F24 with b = 10 x the level: b * (b / 10) + 60, at most 1000
static uint16_t duty(int l) {
    uint32_t b = (uint32_t)l * 10U, d = b * (b / 10U) + 60U;
    return (uint16_t)(d > 1000U ? 1000U : d);
}

// The set level's duty, halved while the battery is nearly flat (never below the dim duty)
static uint16_t bright(void) {
    uint16_t d = duty(level);
    if (saving) d = d / 2U > DIM_DUTY ? (uint16_t)(d / 2U) : (uint16_t)DIM_DUTY;
    return d;
}

// Dark until the first frame: the panel still holds the loader's picture after an update (owner, 2026-12-01)
static void backlight(uint16_t d) {
    if (shown) lcd_backlight(d);
}

void powermgr_light_again(void) { backlight(blanked ? 0 : dimmed ? DIM_DUTY : bright()); }

void powermgr_frame_shown(void) {
    if (shown) return;
    shown = true;
    powermgr_light_again();
}

void powermgr_init(uint32_t now) {
    active_at = idle_since = now;
    lines_seen = scpi_lines() + uart_scpi_lines();
}

void powermgr_activity(uint32_t now) {
    active_at = idle_since = now;
    if (dimmed && !blanked) {
        dimmed = false;
        backlight(bright());
    }
}

bool powermgr_key(uint32_t now) {
    bool was = dimmed;
    powermgr_activity(now);
    return was;
}

// Reg 0xAD = 0 is what stock writes when its backlight timer has run out (bring-up notes section 6)
void powermgr_blank(void) {
    blanked = dimmed = true;  // dimmed: no other path lights it again (activity checks `blanked`)
    lcd_backlight(0);
}

void powermgr_set_brightness(int l) {
    if (l < 1 || l > 10) return;
    level = l;
    if (!dimmed) backlight(bright());
}

int powermgr_brightness(void) { return level; }

void powermgr_set_dim(int c) {
    if (c >= 0 && c < PM_DIM_CHOICES) dim_i = c;
}

int powermgr_dim(void) { return dim_i; }

void powermgr_set_wake(int c) { wake_i = c >= 0 && c < WAKE_CHOICES ? c : WAKE_OFF; }
int powermgr_wake(void) { return wake_i; }

void powermgr_set_autooff(int c) {
    if (c >= 0 && c < PM_OFF_CHOICES) off_i = c;
}

int powermgr_autooff(void) { return off_i; }
bool powermgr_battery_low(void) { return low; }

static enum pm_event battery(uint32_t now, int mv) {
    if (mv < 0) return PM_NONE;  // no reading yet
    if (mv < PM_BATT_WARN_MV) low = true;
    else if (mv >= PM_BATT_CLEAR_MV) low = false;
    if (mv >= PM_BATT_REARM_MV) warned = false;
    int pct = battery_mv_to_percent(mv);
    bool save = saving ? pct <= PM_BATT_SAVE_CLEAR_PCT : pct <= PM_BATT_SAVE_PCT;
    if (save != saving) {
        saving = save;
        if (!dimmed) backlight(bright());
        log_printf("battery: %d mV, %d%%: backlight %s", mv, pct, saving ? "halved" : "back to the set level");
    }
    // Starts below the threshold; only a reading the hysteresis above it cancels a running count (±3 mV jitter).
    // Never while charging: a flat cell on precharge reads under it for minutes (OpenOSC 83cd207); PB0 ends a count
    bool charging = battery_charging();
    if (charging || mv >= PM_BATT_CRIT_MV + PM_BATT_CRIT_HYST_MV) {
        if (crit && charging) log_printf("battery: charging, power-off cancelled");
        crit = false;
    } else if (!crit && mv < PM_BATT_CRIT_MV) {
        crit = true;
        crit_since = now;
        log_printf("battery: %d mV, below %d mV: off in %u s unless it recovers", mv, PM_BATT_CRIT_MV,
                   PM_BATT_CRIT_MS / 1000U);
    } else if (crit && now - crit_since >= PM_BATT_CRIT_MS) {
        return PM_BATTERY_OFF;
    }
    if (low && !warned && !charging) {
        warned = true;
        log_printf("battery: %d mV, low", mv);
        return PM_BATTERY_WARN;
    }
    return PM_NONE;
}

enum pm_event powermgr_poll(uint32_t now, int mv, bool keep_on) {
    uint32_t lines = scpi_lines() + uart_scpi_lines();
    if (lines != lines_seen) {  // a command line holds auto-off back; the dim counts keys only (owner, 2026-11-30)
        lines_seen = lines;
        idle_since = now;
    }
    enum pm_event e = battery(now, mv);
    if (e != PM_NONE) return e;
    if (dim_i && !dimmed && now - active_at >= dim_ms[dim_i]) {
        dimmed = true;
        backlight(DIM_DUTY);
        log_printf("dimmed after %lu s", (unsigned long)(dim_ms[dim_i] / 1000U));
    }
    if (keep_on) idle_since = now;  // the full time again once USB or the generator is off
    if (off_i && now - idle_since >= off_ms[off_i]) return PM_AUTO_OFF;
    return PM_NONE;
}
