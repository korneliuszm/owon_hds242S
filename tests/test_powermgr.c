// Host test for powermgr.c's backlight: the set level, dim and wake, the low-battery halving, and the blank at the end
// of the power-off hold (nothing relights it). lcd.c, log and the SCPI line counters are stubs.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "battery.h"
#include "lcd.h"
#include "log.h"
#include "power_scpi.h"
#include "powermgr.h"
#include "scpi.h"
#include "uart_scpi.h"
#include "ui/menu_scope.h"

static int fails;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                              \
        }                                                         \
    } while (0)

static int duty_now = -1;
void lcd_backlight(uint16_t duty) { duty_now = duty; }
void log_printf(const char *fmt, ...) { (void)fmt; }
uint32_t uart_scpi_lines(void) { return 0; }
static bool charging;
bool battery_charging(void) { return charging; }  // battery.c's host build has no PB0

static void line(void) {  // a command line over USB: scpi.c counts it
    char l[] = "*OPC";
    char r[8];
    scpi_out_t o = {.buf = r, .cap = sizeof r};
    scpi_execute(l, strlen(l), &o);
}

static int32_t rows[256];  // the menu rows behind the scope paths (scope_ui_setting in the firmware)
static int32_t row_get(uint16_t id) { return rows[id & 0xFF]; }
static void row_set(uint16_t id, int32_t v) { rows[id & 0xFF] = v; }

int main(void) {
    scpi_init("SER", "T");
    power_scpi_register();
    power_scpi_rows(row_get, row_set);
    powermgr_init(0);
    duty_now = 0;
    powermgr_set_brightness(5);
    CHECK(duty_now == 0);  // dark until the first frame: the loader's picture is still on the panel
    powermgr_frame_shown();
    CHECK(duty_now == 310);  // 50 * 5 + 60
    powermgr_set_dim(1);     // 30 s
    CHECK(powermgr_poll(29000, 4000, false) == PM_NONE && duty_now == 310);
    CHECK(powermgr_poll(30000, 4000, false) == PM_NONE && duty_now == 60);
    CHECK(powermgr_key(31000) && duty_now == 310);  // the key only woke the screen

    // The display timeout counts only keys (owner, 2026-11-30): command lines keep the scope from switching off, but
    // neither hold the dim back nor wake a dimmed screen
    powermgr_set_autooff(1);  // 10 min
    line();
    CHECK(powermgr_poll(40000, 4000, false) == PM_NONE && duty_now == 310);
    CHECK(powermgr_poll(60999, 4000, false) == PM_NONE && duty_now == 310);
    CHECK(powermgr_poll(61000, 4000, false) == PM_NONE && duty_now == 60);  // 30 s after the key, lines or not
    line();
    CHECK(powermgr_poll(70000, 4000, false) == PM_NONE && duty_now == 60);  // a line does not wake it
    uint32_t t = 70000;
    for (; t < 1000000U; t += 60000U) {  // a line a minute for 15 min: never off
        line();
        CHECK(powermgr_poll(t, 4000, false) == PM_NONE);
    }
    uint32_t last = t - 60000U;
    CHECK(powermgr_poll(last + 599999U, 4000, false) == PM_NONE);
    CHECK(powermgr_poll(last + 600000U, 4000, false) == PM_AUTO_OFF);  // 10 min after the last line
    powermgr_set_autooff(0);
    CHECK(powermgr_key(last + 600001U) && duty_now == 310);
    powermgr_init(31500);

    // The power-off hold completes: dark, and nothing brings it back
    powermgr_blank();
    CHECK(duty_now == 0);
    powermgr_activity(32000);
    powermgr_set_brightness(9);
    CHECK(duty_now == 0);
    CHECK(powermgr_poll(33000, 3640, false) == PM_BATTERY_WARN && duty_now == 0);  // under the 5 % save point: no write
    CHECK(powermgr_poll(33001, 4100, false) == PM_NONE && duty_now == 0);          // and back above 8 %
    CHECK(powermgr_key(34000) && duty_now == 0);  // a key is dropped (as when dimmed), the screen stays dark

    // Charging stops the low-battery power-off (OpenOSC 83cd207): no count starts, and PB0 ends a running one
    powermgr_init(100000);
    charging = true;
    uint32_t c = 100000;
    for (; c < 100000U + 3 * PM_BATT_CRIT_MS; c += 1000U) CHECK(powermgr_poll(c, PM_BATT_CRIT_MV - 100, false) == PM_NONE);
    charging = false;
    uint32_t c0 = c;
    CHECK(powermgr_poll(c0, PM_BATT_CRIT_MV - 100, false) == PM_BATTERY_WARN);  // the warning waits for the charger to stop
    CHECK(powermgr_poll(c0 + PM_BATT_CRIT_MS - 1U, PM_BATT_CRIT_MV - 100, false) == PM_NONE);
    charging = true;  // plugged in during the count
    CHECK(powermgr_poll(c0 + PM_BATT_CRIT_MS, PM_BATT_CRIT_MV - 100, false) == PM_NONE);
    charging = false;
    CHECK(powermgr_poll(c0 + PM_BATT_CRIT_MS + 1U, PM_BATT_CRIT_MV - 100, false) == PM_NONE);  // a new count began
    CHECK(powermgr_poll(c0 + 2U * PM_BATT_CRIT_MS + 1U, PM_BATT_CRIT_MV - 100, false) == PM_BATTERY_OFF);
    powermgr_init(0);

    // The same settings over SCPI (power_scpi.c), as OpenOSC names them
    char text[96], rbuf[160];
    struct {
        const char *cmd, *want;
    } cases[] = {
        {"SYST:POW:TIM 30;:SYST:POW:TIM?", "30"}, {"SYST:POW:TIM 15;:SYST:ERR?", "-222,\"Data out of range\""},
        {"SYST:POW:TIM?", "30"},                  {"SYST:DISP:TIM 300;:SYST:DISP:TIM?", "300"},
        {"SYST:DISP:TIM 600;:SYST:DISP:TIM?", "600"}, {"SYST:DISP:TIM 1800;:SYST:DISP:TIM?", "1800"},
        {"SYST:DISP:TIM 120;:SYST:ERR?", "-222,\"Data out of range\""}, {"SYST:DISP:DIM?", "6"},
        {"SYST:DISP:DIM 10;:SYST:ERR?", "-222,\"Data out of range\""},  {"SYST:DISP:DIM 6;:SYST:ERR?", "0,\"No error\""},
        {"SYST:POW:TIM 0;:SYST:POW:TIM?", "0"},
        // SYST:SET (OpenOSC #333): settings.json paths, JSON values
        {"SYST:SET? \"power.wake\"", "\"off\""}, {"SYST:SET \"power.wake\",\"scope\";:SYST:SET? \"power.wake\"", "\"scope\""},
        {"SYST:SET \"power.wake\",\"all\";:SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET \"power.wake\",scope;:SYST:ERR?", "-104,\"Data type error\""},
        {"SYST:SET \"power.wake\",\"off\";:SYST:SET? \"power.wake\"", "\"off\""},
        {"SYST:SET \"display.brightness\",65;:SYST:SET? \"display.brightness\"", "70"},
        {"SYST:SET \"display.brightness\",5;:SYST:ERR?", "-222,\"Data out of range\""},
        {"SYST:SET \"display.brightness\",\"65\";:SYST:ERR?", "-104,\"Data type error\""},
        {"SYST:SET \"display.backlight_timeout_s\",1800;:SYST:DISP:TIM?", "1800"},
        {"SYST:SET \"display.backlight_timeout_s\",60;:SYST:DISP:TIM?", "60"},
        {"SYST:SET \"display.backlight_timeout_s\",120;:SYST:ERR?", "-222,\"Data out of range\""},
        {"SYST:SET \"power_off_minutes\",30;:SYST:POW:TIM?", "30"},
        {"SYST:SET? \"hold_ms\"", "1000"}, {"SYST:SET \"hold_ms\",1500;:SYST:ERR?", "-222,\"Data out of range\""},
        {"SYST:SET? \"generator.startup_output\"", "\"off\""},
        {"SYST:SET \"generator.startup_output\",\"restore\";:SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET? \"display.swap_channels\"", "false"},
        {"SYST:SET \"display.swap_channels\",true;:SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET \"display.swap_channels\",OFF;:SYST:ERR?", "0,\"No error\""},
        {"SYST:SET? \"scope.keys.keep_offset\"", "true"},
        {"SYST:SET? \"generator.reference_output\"", "true"},
        {"SYST:SET \"generator.reference_output\",false;:SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET? \"display.language\"", "NAN"}, {"SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET? display.brightness", "NAN"}, {"SYST:ERR?", "-104,\"Data type error\""},
        {"SYST:SET:KEYS? \"power.wake\"", "4,4,\"off\",\"dmm\",\"scope\",\"both\""},
        {"SYST:SET:KEYS? \"power_off_minutes\",2", "4,2,30,60"},
        {"SYST:SET:KEYS? \"display.brightness\"", "0,0"},
        {"SYST:SET:KEYS? \"power\"", "1,1,\"power.wake\""},
        {"SYST:SET:KEYS? \"nothing\"", "NAN"},
        {"SYST:SET \"power_off_minutes\",0;:SYST:POW:TIM?", "0"},
        // the scope's paths, through the menu rows: System > Colors, Decode > View
        {"SYST:SET? \"scope.appearance.scheme\"", "\"current\""},
        {"SYST:SET \"scope.appearance.scheme\",\"high_contrast\";:SYST:SET? \"scope.appearance.scheme\"", "\"high_contrast\""},
        {"SYST:SET \"scope.appearance.scheme\",\"daylight\";:SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET \"scope.decoder.view\",\"table\";:SYST:SET? \"scope.decoder.view\"", "\"table\""},
        {"SYST:SET \"scope.decoder.view\",\"split\";:SYST:ERR?", "-224,\"Illegal parameter value\""},
        {"SYST:SET:KEYS? \"scope\"", "3,3,\"scope.appearance.scheme\",\"scope.decoder.view\",\"scope.keys.keep_offset\""},
        {"SYST:SET:KEYS? \"scope.decoder.view\"", "2,2,\"annotations\",\"table\""},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        snprintf(text, sizeof text, "%s", cases[i].cmd);
        scpi_out_t o = {.buf = rbuf, .cap = sizeof rbuf - 1};
        bool r = scpi_execute(text, strlen(text), &o);
        rbuf[o.len] = 0;
        if (o.len && rbuf[o.len - 1] == '\n') rbuf[o.len - 1] = 0;
        if (!r || strcmp(rbuf, cases[i].want) != 0) fprintf(stderr, "%s -> %s, want %s\n", cases[i].cmd, rbuf, cases[i].want), fails++;
    }
    CHECK(powermgr_autooff() == 0 && powermgr_dim() == 2 && powermgr_brightness() == 7 && powermgr_wake() == 0);
    CHECK(rows[UI_SYS_SCHEME & 0xFF] == 1 && rows[UI_DEC_VIEW & 0xFF] == 1);
    {  // every path, from the start
        char l[] = "SYST:SET:KEYS? \"\"";
        char r[512];
        scpi_out_t o = {.buf = r, .cap = sizeof r - 1};
        scpi_execute(l, strlen(l), &o);
        r[o.len] = 0;
        const char *want = "12,12,\"display.brightness\",\"display.backlight_timeout_s\",";
        CHECK(!strncmp(r, want, strlen(want)));
    }

    if (fails) {
        fprintf(stderr, "%d failures\n", fails);
        return 1;
    }
    printf("powermgr: ok\n");
    return 0;
}
