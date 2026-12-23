// scope.c's trigger coupling on a fake FPGA, against stock's writes for the same steps
// (tools/re/fpgasweep.py, 2026-11-30): 0x2F, and the levels 0x33/0x34 kept per coupling, AC's without the position;
// the input coupling and bandwidth limit; Force trigger (reg 30, checked on the scope 2026-12-02).
#include <stdarg.h>
#include <stdio.h>

#include "scope.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static int failures;

void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) { return index == 0x3B || index == 0x4E ? 1 : 0; }
uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static void expect(const char *step, uint16_t r2f, uint16_t r33, uint16_t r34) {
    if (regs[0x2F] != r2f || regs[0x33] != r33 || regs[0x34] != r34) {
        printf("FAIL %s: 2F=%04X 33=%04X 34=%04X, want %04X %04X %04X\n", step, regs[0x2F], regs[0x33],
               regs[0x34], r2f, r33, r34);
        failures++;
    }
}

static void expect_trigger(const char *step, bool ac, int level_mv) {
    struct scope_trigger t;
    scope_trigger(&t);
    if ((t.coupling == SCOPE_TC_AC) != ac || t.level_mv != level_mv) {
        printf("FAIL %s: ac %d level %d mV, want %d %d\n", step, (int)t.coupling, t.level_mv, ac, level_mv);
        failures++;
    }
}

static void expect_reg(const char *what, uint8_t reg, uint16_t want) {
    if (regs[reg] != want) {
        printf("FAIL %s: reg %02X = %04X, want %04X\n", what, reg, regs[reg], want);
        failures++;
    }
}

int main(void) {
    scope_init();  // CH1 1 V/div, 480 mV rising, DC
    scope_set_probe(1, 1);  // stock's 1X: the expected writes are stock's (the firmware's default is 10X)
    scope_set_probe(2, 1);
    expect("boot", 0, 0x000C, 0x0000);
    scope_set_coupling(true);  // AC level of this unit's settings: 0
    expect("AC", 1, 0x0000, 0xFFF4);
    expect_trigger("AC", true, 0);
    scope_set_trigger_mv(1000);
    expect("AC level 1 V", 1, 0x0019, 0x000D);
    scope_set_pos(1, 25);  // +1 div: the AC thresholds stay
    expect("AC, position +1 div", 1, 0x0019, 0x000D);
    scope_set_coupling(false);  // DC: 480 mV again, now above the moved position
    expect("DC", 0, 0x0025, 0x0019);
    expect_trigger("DC", false, 480);
    scope_set_edge(true);  // stock rewrites only 0x31 here; ours moves the band to the falling side
    expect("DC falling", 0, 0x0031, 0x0025);
    scope_set_coupling(true);
    expect("AC falling", 1, 0x0025, 0x0019);
    expect_trigger("AC falling", true, 1000);
    scope_set_coupling(false);
    expect("DC falling again", 0, 0x0031, 0x0025);
    if (!failures) printf("trigger coupling: all steps match stock\n");

    // Input coupling (reg 29, 2 bits a channel: 1 DC, 0 AC, 2 GND) and the bandwidth limit (reg 2E), measured 2026-12-01
    expect_reg("boot", 0x29, 0x5);
    scope_set_input(1, SCOPE_IN_AC);
    expect_reg("CH1 AC, CH2 off: both fields CH1's", 0x29, 0x0);
    scope_set_input(2, SCOPE_IN_GND);
    expect_reg("CH2 GND while off", 0x29, 0x0);
    scope_set_display(2, true);
    expect_reg("CH2 on: its own field", 0x29, 0x8);
    scope_set_pos(1, 0);  // a front-end rewrite keeps them
    expect_reg("kept over a position change", 0x29, 0x8);
    scope_set_display(2, false);
    expect_reg("CH2 off again", 0x29, 0x0);
    scope_set_input(1, SCOPE_IN_DC);
    scope_set_input(2, SCOPE_IN_DC);
    expect_reg("DC again", 0x29, 0x5);
    scope_set_bwl(2, true);
    expect_reg("CH2 BWL", 0x2E, 0x2);
    scope_set_bwl(1, true);
    scope_set_bwl(2, false);
    expect_reg("CH1 BWL", 0x2E, 0x1);
    if (scope_set_input(3, SCOPE_IN_AC) || scope_set_input(1, (enum scope_input)3) || scope_set_bwl(0, true)) {
        printf("FAIL: a bad channel or coupling was taken\n");
        failures++;
    }
    expect_reg("after the refusals", 0x29, 0x5);
    struct scope_channel c;
    scope_channel(1, &c);
    if (c.input != SCOPE_IN_DC || !c.bwl) {
        printf("FAIL scope_channel: input %u bwl %d\n", c.input, c.bwl);
        failures++;
    }

    // Force trigger: reg 30 = the trigger source; nothing while stopped
    regs[0x30] = 0;
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    if (!scope_force_trigger()) {
        printf("FAIL: force refused while running\n");
        failures++;
    }
    expect_reg("force, CH1", 0x30, 1);
    scope_set_display(2, true);
    scope_set_source(2);
    regs[0x30] = 0;
    scope_force_trigger();
    expect_reg("force, CH2", 0x30, 2);
    scope_run(false);
    scope_poll();
    regs[0x30] = 0;
    if (scope_force_trigger()) {
        printf("FAIL: force taken while stopped\n");
        failures++;
    }
    expect_reg("stopped: no write", 0x30, 0);

    // Stopped, CH2 100 mV -> 500 mV/div: stock's gain and shifts (08023090), the record keeps its V/div; Run resets them
    regs[0x11] = 0;
    scope_set_range_ch(2, 5);
    expect_reg("stopped gain CH2", 0x6D, 0xCC);  // 0x400 x 100 / 500
    expect_reg("stopped shift CH2", 0x6F, 0xFFCE);  // the position, -50
    expect_reg("stopped shift 2 CH2", 0x71, 0x32);
    expect_reg("stopped gain CH1", 0x6C, 0x400);
    expect_reg("redraw", 0x11, 1);
    scope_channel(2, &c);
    if (c.range != 5 || c.rec_range != 3) {
        printf("FAIL stopped V/div: range %u rec_range %u, want 5 and 3\n", c.range, c.rec_range);
        failures++;
    }
    scope_run(true);
    expect_reg("run: gain back", 0x6D, 0x400);
    scope_channel(2, &c);
    if (c.rec_range != 5) {
        printf("FAIL running: rec_range %u, want 5\n", c.rec_range);
        failures++;
    }
    return failures ? 1 : 0;
}
