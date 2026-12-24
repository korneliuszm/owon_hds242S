// scope_keys.c on scope.c with a fake FPGA (zeroed record: the fallbacks): the F1-F3 modes, what the arrows do in
// each, channel and sweep cycling, the speed-up of repeated arrows, and the holds that undo their tap.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "keys.h"
#include "scope_hw.h"
#include "scope_keys.h"
#include "vdiv.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static int failures, checks;

void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) {
    return index == 0x3B || index == 0x4E ? 1 : index == 0x62 || index == 0x63 ? regs[index] : 0;
}
uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

static char toast[40];
static uint32_t now = 10000;

// CH1's V/div name at the probe tip, as the top bar shows it
static const char *vd(void) {
    static struct scope_channel c;
    scope_channel(1, &c);
    return sk_vdiv_name(&c);
}

static bool press(int key) {
    now += 1000;
    return sk_key(key, 0, now, toast, sizeof toast);
}
// The nth auto-repeat of a held arrow (the step doubles every 4)
static bool rep(int key, unsigned n) {
    now += 80;
    return sk_key(key, n, now, toast, sizeof toast);
}

static int range_of(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    return c.range;
}
static int pos_of(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    return c.pos;
}
static enum scope_sweep sweep(void) {
    struct scope_trigger t;
    scope_trigger(&t);
    return t.sweep;
}
static unsigned tb_index(void) {
    struct scope_info si;
    scope_info(&si);
    return si.timebase;
}

enum { TB_5NS = 0, TB_500US = 15, TB_1MS = 16, TB_10S = 28 };

static void test_boot_and_trigger(void) {
    scope_init();  // 1 ms, CH1 only, 480 mV, Auto
    scope_set_probe(1, 1);  // the names and steps below are at 1X (the firmware's default is 10X)
    scope_set_probe(2, 1);
    sk_init();
    CHECK(sk_focus() == SK_TRIG && sk_channel() == 1, "boots in Trigger, CH1");
    CHECK(!press(KEY_PLAY) && !press(KEY_BACK) && !press(KEY_F4) && !press(KEY_HOR), "other keys are not ours");
    CHECK(press(KEY_UP) && scope_trigger_mv() == 600, "Up: next 200 mV step: %d (%s)", scope_trigger_mv(), toast);
    press(KEY_DOWN);
    press(KEY_DOWN);
    CHECK(scope_trigger_mv() == 200, "Down twice: 400, 200: %d", scope_trigger_mv());
    CHECK(!toast[0], "no toast: the top bar shows the level (%s)", toast);

    // Left/Right: the trigger point; a tap is 1 column, repeats double the step every 4, up to a division
    CHECK(sk_step(0) == 1 && sk_step(3) == 1 && sk_step(4) == 2 && sk_step(8) == 4 && sk_step(12) == 8 &&
              sk_step(16) == 16 && sk_step(20) == 25 && sk_step(1000) == 25,
          "step by repeat count");
    scope_set_hoff(0);
    press(KEY_LEFT);
    CHECK(scope_hoff() == 1, "Left: 1 column: %d", (int)scope_hoff());
    for (unsigned r = 1; r <= 3; r++) rep(KEY_LEFT, r);
    CHECK(scope_hoff() == 4, "repeats 1-3 are one column each: %d", (int)scope_hoff());
    for (unsigned r = 4; r <= 7; r++) rep(KEY_LEFT, r);
    CHECK(scope_hoff() == 4 + 4 * 2, "repeats 4-7 two columns each: %d", (int)scope_hoff());
    scope_set_hoff(0);
    for (unsigned r = 20; r < 23; r++) rep(KEY_LEFT, r);
    CHECK(scope_hoff() == 75, "capped at a division: %d", (int)scope_hoff());
    scope_set_hoff(1);
    rep(KEY_RIGHT, 4);  // 2 from 1 would cross the centre: stops there
    CHECK(scope_hoff() == 0, "a fast step stops at the centre: %d", (int)scope_hoff());

    // Up/Down level: a held arrow steps it up to 8 times as far (0.2 div: 200 mV at 1 V/div)
    scope_set_trigger_mv(0);
    rep(KEY_UP, 4);  // 2x: 400 mV
    CHECK(scope_trigger_mv() == 400, "level repeat doubles: %d", scope_trigger_mv());
    rep(KEY_UP, 40);  // capped at 8x: 1.6 V, to the next multiple
    CHECK(scope_trigger_mv() == 1600, "level capped at 8x: %d", scope_trigger_mv());
    scope_set_trigger_mv(480);
    scope_set_hoff(0);
}

static void test_sweep_cycle(void) {
    sk_init();
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    press(KEY_F2);  // another mode first: F3 only selects
    press(KEY_F3);
    CHECK(sk_focus() == SK_TRIG && sweep() == SCOPE_SWEEP_AUTO, "F3 from another mode only selects Trigger");
    press(KEY_F3);
    CHECK(sweep() == SCOPE_SWEEP_NORMAL && !toast[0], "F3 again: Normal, on the card (%s)", toast);
    press(KEY_F3);
    CHECK(sweep() == SCOPE_SWEEP_SINGLE, "then Single");
    press(KEY_F3);
    CHECK(sweep() == SCOPE_SWEEP_AUTO, "then Auto");
    // Stopped, the choice waits for Run: no full setup, the toast says so; a hold takes it back without starting
    scope_run(false);
    regs[0x11] = 0x55;
    regs[0x2D] = 0;  // as a finished Single leaves it: the gateware would go on at another sweep in 31 (bits 13:12)
    regs[0x31] = 0xAA;
    struct scope_info i;
    press(KEY_F3);
    scope_info(&i);
    CHECK(sweep() == SCOPE_SWEEP_NORMAL && !i.running && !strcmp(toast, "Normal at Run") && regs[0x11] == 0x55, "stopped: %s", toast);
    CHECK(regs[0x31] == 0xAA, "stopped, the sweep isn't written: 31=%04X", regs[0x31]);
    scope_set_edge(SCOPE_EDGE_FALL);
    CHECK(regs[0x31] == 1, "nor by an edge change: 31=%04X", regs[0x31]);
    scope_set_edge(SCOPE_EDGE_RISE);
    press(KEY_F3);
    scope_info(&i);
    CHECK(sweep() == SCOPE_SWEEP_SINGLE && !i.running && !strcmp(toast, "Single at Run"), "Single too: %s", toast);
    sk_hold(KEY_F3, now, toast, sizeof toast);
    scope_info(&i);
    CHECK(sweep() == SCOPE_SWEEP_NORMAL && !i.running, "a hold stopped: the tap taken back, still stopped");
    scope_run(true);
    CHECK(regs[0x31] == SCOPE_SWEEP_NORMAL << 12, "Run writes it: 31=%04X", regs[0x31]);
    press(KEY_F3);  // running, the tap arms a Single; its capture ends before the hold
    scope_stop_now();
    sk_hold(KEY_F3, now, toast, sizeof toast);
    scope_info(&i);
    CHECK(sweep() == SCOPE_SWEEP_NORMAL && i.running, "a hold while running: running again");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
}

static void test_scale(void) {
    sk_init();
    scope_set_range_ch(1, 6);  // 1 V
    scope_set_timebase(TB_1MS);
    press(KEY_F1);
    CHECK(sk_focus() == SK_SCALE && sk_channel() == 1, "F1: Scale on CH1");
    press(KEY_UP);
    CHECK(range_of(1) == 7 && !strcmp(vd(), "2V") && !toast[0], "Up: 2 V/div (%s)", toast);
    press(KEY_DOWN);
    press(KEY_DOWN);
    CHECK(range_of(1) == 5, "Down twice: 500 mV: %d", range_of(1));
    press(KEY_DOWN);
    CHECK(range_of(1) == 4 && !strcmp(vd(), "200mV"), "Down again: 200 mV, across the attenuator (%s)", toast);
    scope_set_range_ch(1, 1);
    press(KEY_DOWN);
    CHECK(range_of(1) == 0 && !strcmp(vd(), "10mV") && !toast[0], "Down: 10 mV (%s)", toast);
    press(KEY_DOWN);
    CHECK(range_of(1) == 0 && strstr(toast, "CH1 10mV, limit"), "the lowest range holds (%s)", toast);
    scope_set_range_ch(1, 9);
    press(KEY_UP);
    CHECK(range_of(1) == 9 && strstr(toast, "CH1 10V, limit"), "and the highest (%s)", toast);
    scope_set_probe(1, 10);  // names at the probe tip: the same ladder, 100 mV to 100 V
    press(KEY_DOWN);
    CHECK(range_of(1) == 8 && !strcmp(vd(), "50V"), "10X: 5 V at the BNC is 50 V (%s)", toast);
    scope_set_range_ch(1, 0);
    press(KEY_DOWN);
    CHECK(strstr(toast, "CH1 100mV, limit"), "10X: the lowest is 100 mV at the tip (%s)", toast);
    scope_set_probe(1, 1000);  // 1000X: 10 V to 10 kV per division at the tip
    scope_set_range_ch(1, 9);
    press(KEY_UP);
    CHECK(range_of(1) == 9 && strstr(toast, "CH1 10kV, limit"), "1000X: 10 V at the BNC is 10 kV (%s)", toast);
    press(KEY_DOWN);
    CHECK(range_of(1) == 8 && !strcmp(vd(), "5kV"), "1000X: 5 kV (%s)", toast);
    scope_set_range_ch(1, 0);
    press(KEY_DOWN);
    CHECK(strstr(toast, "CH1 10V, limit"), "1000X: the lowest is 10 V at the tip (%s)", toast);
    CHECK(sk_range_tip_mv(&(struct scope_channel){.range = 9, .probe = 1000}) == 10000000L, "10 kV/div in mV at the tip");
    scope_set_probe(1, 1);
    scope_set_range_ch(1, 9);

    press(KEY_RIGHT);
    CHECK(tb_index() == TB_1MS + 1 && !toast[0], "Right: next timebase: %u (%s)", tb_index(), toast);
    press(KEY_LEFT);
    press(KEY_LEFT);
    CHECK(tb_index() == TB_1MS - 1, "Left twice: %u", tb_index());
    scope_set_timebase(0);
    press(KEY_LEFT);
    CHECK(tb_index() == 0 && strstr(toast, "limit"), "first timebase holds (%s)", toast);
    scope_set_timebase(TB_10S);
    press(KEY_RIGHT);
    CHECK(tb_index() == TB_10S && strstr(toast, "limit"), "last timebase holds (%s)", toast);
    scope_set_timebase(TB_1MS);

    // held arrows step once per 500 ms (OpenOSC #280): repeats every 80 ms; a fresh press always steps
    press(KEY_RIGHT);
    for (unsigned i = 1; i <= 6; i++) rep(KEY_RIGHT, i);  // 480 ms after the press
    CHECK(tb_index() == TB_1MS + 1, "held Right: one step in 480 ms: %u", tb_index());
    rep(KEY_RIGHT, 7);  // 560 ms
    CHECK(tb_index() == TB_1MS + 2, "and the next after 500 ms: %u", tb_index());
    now += 3000;
    rep(KEY_RIGHT, 8);  // a late repeat: one step, not a burst
    CHECK(tb_index() == TB_1MS + 3, "late repeat: one step: %u", tb_index());
    press(KEY_LEFT);
    press(KEY_LEFT);
    press(KEY_LEFT);
    CHECK(tb_index() == TB_1MS, "presses always step: %u", tb_index());
    rep(KEY_LEFT, 1);  // 80 ms after the last press: held back
    CHECK(tb_index() == TB_1MS, "a repeat 80 ms after a press waits: %u", tb_index());
    now += 500;
    rep(KEY_LEFT, 2);
    CHECK(tb_index() == TB_1MS - 1, "Left repeats on its own timer: %u", tb_index());
    now += 1000;  // a card switch at the moment of a step clears the timers: the next repeat passes
    sk_key(KEY_RIGHT, 0, now, toast, sizeof toast);
    sk_key(KEY_F2, 0, now, toast, sizeof toast);
    sk_key(KEY_F1, 0, now, toast, sizeof toast);
    rep(KEY_RIGHT, 1);
    CHECK(tb_index() == TB_1MS + 1, "the first repeat after a card switch passes: %u", tb_index());
    scope_set_timebase(TB_1MS);

    // F1 again: CH2 when on (it boots at 100 mV)
    press(KEY_F1);
    CHECK(sk_channel() == 1 && strstr(toast, "CH2 is off"), "CH2 off: stays on CH1 (%s)", toast);
    scope_set_display(2, true);
    press(KEY_F1);
    CHECK(sk_channel() == 2 && strstr(toast, "CH2 scale"), "F1 again: CH2 (%s)", toast);
    press(KEY_UP);
    CHECK(range_of(2) == 4 && range_of(1) == 9, "CH2 from 100 mV: 200 mV: %d, CH1 kept %d", range_of(2), range_of(1));
    press(KEY_UP);
    press(KEY_UP);
    CHECK(range_of(2) == 6, "then 500 mV and 1 V");
    press(KEY_F1);
    CHECK(sk_channel() == 1, "F1 again: back to CH1");
    press(KEY_F1);
    press(KEY_F2);  // other mode keeps the channel
    CHECK(sk_channel() == 2, "F2 from Scale keeps CH2 (%d)", sk_channel());
    CHECK(sk_focus() == SK_POS, "F2: Position");
    scope_set_display(2, false);
    CHECK(sk_channel() == 1, "CH2 turned off: CH1 again");
    scope_set_range_ch(1, 6);
}

static void test_position(void) {
    sk_init();
    scope_set_display(2, true);
    scope_set_pos(1, 0);
    scope_set_pos(2, 0);
    scope_set_hoff(0);
    press(KEY_F2);
    CHECK(sk_focus() == SK_POS, "F2: Position");
    press(KEY_UP);
    CHECK(pos_of(1) == 1 && strstr(toast, "CH1 pos 0.04div"), "Up: 1 count, 0.04 div (%s)", toast);
    rep(KEY_UP, 4);
    rep(KEY_UP, 8);
    CHECK(pos_of(1) == 1 + 2 + 4, "repeating Up doubles: %d", pos_of(1));
    for (int i = 0; i < 6; i++) rep(KEY_UP, 20);
    CHECK(pos_of(1) == 100 && strstr(toast, "limit"), "limit +4 div: %d (%s)", pos_of(1), toast);
    rep(KEY_DOWN, 20);
    rep(KEY_DOWN, 20);
    CHECK(pos_of(1) == 50, "down again: %d", pos_of(1));
    scope_set_pos(1, 3);
    press(KEY_DOWN);
    rep(KEY_DOWN, 4);  // 3 to 2, then a repeat of 2: to 0, no further
    CHECK(pos_of(1) == 0, "stops at zero: %d", pos_of(1));
    CHECK(pos_of(2) == 0, "CH2 untouched");

    press(KEY_F2);  // CH2
    CHECK(sk_channel() == 2, "F2 again: CH2");
    press(KEY_DOWN);
    CHECK(pos_of(2) == -1 && pos_of(1) == 0, "arrows move CH2: %d, %d", pos_of(2), pos_of(1));

    // Left/Right: the trigger point, the same quantity as in Trigger mode
    scope_set_hoff(0);
    press(KEY_RIGHT);
    CHECK(scope_hoff() == -1 && strstr(toast, "Trig point -0.04div"), "Right: %d (%s)", (int)scope_hoff(), toast);
    press(KEY_F3);
    press(KEY_LEFT);
    CHECK(scope_hoff() == 0 && strstr(toast, "Trig point"), "Trigger mode: the same value moves: %d (%s)", (int)scope_hoff(), toast);

    // Stopped: no channel position (the record would not follow); the horizontal one pans
    scope_run(false);
    press(KEY_F2);
    press(KEY_UP);
    CHECK(pos_of(2) == -1 && strstr(toast, "Run first"), "stopped: channel position refused (%s)", toast);
    press(KEY_LEFT);
    CHECK(scope_hoff() == 1, "stopped: the pan moves: %d", (int)scope_hoff());
    scope_run(true);
    scope_set_pos(2, 0);
    scope_set_hoff(0);
    scope_set_display(2, false);
}

static int64_t level_uv(void) {
    struct scope_trigger t;
    scope_trigger(&t);
    return t.level_uv;
}

static void test_holds(void) {
    sk_init();
    scope_set_timebase(TB_1MS);
    scope_set_range_ch(1, 6);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    scope_set_hoff(30);
    regs[0x62] = 40;  // CH1 max and min: +1.6 V and -0.8 V at 1 V/div
    regs[0x63] = (uint16_t)-20;
    press(KEY_F3);  // the tap of a hold on F3 while in Trigger mode: Normal
    CHECK(sweep() == SCOPE_SWEEP_NORMAL, "the tap cycled");
    CHECK(sk_hold(KEY_F3, now, toast, sizeof toast), "F3 hold handled");
    CHECK(sweep() == SCOPE_SWEEP_AUTO, "the hold took the cycle back");
    CHECK(scope_trigger_mv() == 400, "level 50%%: %d mV", scope_trigger_mv());
    CHECK(scope_hoff() == 0, "trigger point centred: %d", (int)scope_hoff());
    // A midpoint within half a count of 0 V is exactly 0 V, on every range and probe (OpenOSC #55)
    for (int r = 0; r < 10; r++) {
        for (int pr = 1; pr <= 100; pr *= 10) {
            scope_set_range_ch(1, r);
            scope_set_probe(1, pr);
            regs[0x62] = 20;  // +20 and -19 counts: the midpoint is half a count
            regs[0x63] = (uint16_t)-19;
            sk_hold(KEY_F3, now, toast, sizeof toast);
            CHECK(level_uv() == 0, "range %d probe %d: half a count snaps to 0: %lld uV", r, pr, (long long)level_uv());
            regs[0x62] = 20;  // +20 and -18: one count, kept
            regs[0x63] = (uint16_t)-18;
            sk_hold(KEY_F3, now, toast, sizeof toast);
            CHECK(level_uv() != 0, "range %d probe %d: a whole count stays: %lld uV", r, pr, (long long)level_uv());
        }
    }
    scope_set_probe(1, 1);
    scope_set_range_ch(1, 6);
    CHECK(sk_midpoint_uv(499, 1000) == 0 && sk_midpoint_uv(-20000, 1000) == 0 && sk_midpoint_uv(20000, 1000) == 0 && sk_midpoint_uv(20001, 1000) == 20001 &&
              sk_midpoint_uv(-20001.4, 1000) == -20001 && sk_midpoint_uv(200000, 10000) == 0 && sk_midpoint_uv(300000, 10000) == 300000 &&
              sk_midpoint_uv(-200, 10) == 0 && sk_midpoint_uv(-201, 10) == -201 && sk_midpoint_uv(401, 10) == 401,
          "snap arithmetic");
    regs[0x62] = 40;
    regs[0x63] = (uint16_t)-20;
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    sk_hold(KEY_F3, now, toast, sizeof toast);  // no tap before it: the sweep stays
    CHECK(sweep() == SCOPE_SWEEP_SINGLE, "no tap to undo: sweep kept");
    scope_set_sweep(SCOPE_SWEEP_AUTO);

    scope_set_display(2, true);
    scope_set_pos(1, 20);
    scope_set_pos(2, -30);
    scope_set_hoff(40);
    press(KEY_F2);
    press(KEY_F2);  // CH2, as a hold's tap does
    CHECK(sk_channel() == 2, "tap: CH2");
    CHECK(sk_hold(KEY_F2, now, toast, sizeof toast), "F2 hold handled");
    CHECK(sk_channel() == 1, "the hold took the channel change back");
    CHECK(pos_of(1) == 0 && pos_of(2) == 0 && scope_hoff() == 0, "home view: %d %d %d", pos_of(1), pos_of(2), (int)scope_hoff());
    scope_set_pos(1, 20);
    scope_set_hoff(40);
    scope_run(false);
    sk_hold(KEY_F2, now, toast, sizeof toast);
    CHECK(pos_of(1) == 20 && scope_hoff() == 0 && strstr(toast, "Trig point centered"), "stopped: only the trigger point (%s)", toast);
    scope_run(true);
    scope_set_tref(SCOPE_TREF_LEFT);  // Timebase > Trig point 10%: the holds go there, a fast step stops there
    scope_set_hoff(40);
    sk_hold(KEY_F2, now, toast, sizeof toast);
    CHECK(scope_hoff() == 120 && strstr(toast, "View centered"), "home view at 10 %%: %d (%s)", (int)scope_hoff(), toast);
    scope_set_hoff(40);
    sk_hold(KEY_F3, now, toast, sizeof toast);
    CHECK(scope_hoff() == 120 && strstr(toast, "rig point at 10%"), "level 50 %% at 10 %%: %d (%s)", (int)scope_hoff(), toast);
    scope_set_tref(SCOPE_TREF_CENTER);
    CHECK(!sk_hold(KEY_F4, now, toast, sizeof toast), "F4 held with the cursors off: the tap opened the menu");
    CHECK(!sk_hold(KEY_PLAY, now, toast, sizeof toast), "Play's hold is scope_ui's");
    scope_set_pos(1, 0);
    scope_set_display(2, false);
}

static int probe_of(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    return c.probe;
}

static void test_probe_hold(void) {
    sk_init();
    scope_set_display(2, true);
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    press(KEY_F1);  // the tap that selects Scale
    CHECK(sk_hold(KEY_F1, now, toast, sizeof toast) && probe_of(1) == 10 && strstr(toast, "CH1 probe 10X"),
          "hold F1: 10X (%s)", toast);
    sk_hold(KEY_F1, now, toast, sizeof toast);
    CHECK(probe_of(1) == 100 && strstr(toast, "100X"), "then 100X");
    sk_hold(KEY_F1, now, toast, sizeof toast);
    CHECK(probe_of(1) == 1000 && strstr(toast, "CH1 probe 1000X"), "then 1000X (%s)", toast);
    sk_hold(KEY_F1, now, toast, sizeof toast);
    CHECK(probe_of(1) == 1, "and back to 1X");
    CHECK(sk_focus() == SK_SCALE && probe_of(2) == 1, "Scale mode kept, CH2 untouched");
    press(KEY_F1);  // the tap that switches to CH2 is taken back by the hold
    CHECK(sk_channel() == 2, "tap: CH2");
    sk_hold(KEY_F1, now, toast, sizeof toast);
    CHECK(sk_channel() == 1 && probe_of(1) == 10 && probe_of(2) == 1, "hold: CH1's probe, not CH2's (%s)", toast);
    press(KEY_F1);
    press(KEY_F1);  // CH1 again
    press(KEY_F1);
    sk_hold(KEY_F1, now, toast, sizeof toast);
    CHECK(probe_of(1) == 100 && probe_of(2) == 1, "selected channel only");
    scope_set_probe(1, 1);
    scope_set_display(2, false);
}

static void test_cursors(void) {
    sk_init();
    const struct sk_cursors *c = sk_cursors();
    CHECK(!c->on && sk_focus() == SK_TRIG, "cursors off at boot");
    CHECK(!press(KEY_F4), "F4 with the cursors off is the menu's");
    sk_cursors_set(true);
    CHECK(c->on && sk_focus() == SK_ANALYZE && c->line == 0, "on: Analyze owns the arrows, T1");
    int x0 = c->x[0], x1 = c->x[1];
    press(KEY_RIGHT);
    CHECK(c->x[0] == x0 + 1 && c->x[1] == x1, "Right moves T1 only: %d", c->x[0]);
    rep(KEY_LEFT, 4);
    CHECK(c->x[0] == x0 - 1, "a repeat moves 2: %d", c->x[0]);
    press(KEY_UP);
    CHECK(strstr(toast, "T1: L/R") && c->y[0] == 50, "Up on a time line says what moves it (%s)", toast);
    for (int i = 0; i < 40; i++) rep(KEY_LEFT, 20);
    CHECK(c->x[0] == 0 && c->x[1] == x1, "stops at the grid's first line");

    CHECK(press(KEY_F4) && c->line == 1 && sk_focus() == SK_ANALYZE && strstr(toast, "Cursor T2"), "F4: T2 (%s)", toast);
    press(KEY_F4);
    CHECK(c->line == 2 && !strcmp(sk_cursor_name(), "T1+2"), "then both");
    scope_set_hoff(0);
    int d = c->x[1] - c->x[0];
    for (int i = 0; i < 20; i++) rep(KEY_RIGHT, 20);
    CHECK(c->x[1] == 300 && c->x[1] - c->x[0] == d, "both keep their distance and stop together: %d %d", c->x[0], c->x[1]);
    press(KEY_F4);
    CHECK(c->line == 3 && !strcmp(sk_cursor_name(), "V1"), "then V1");
    press(KEY_UP);
    CHECK(c->y[0] == 51 && c->y[1] == -50, "Up moves V1: %d %d", c->y[0], c->y[1]);
    press(KEY_RIGHT);
    CHECK(strstr(toast, "V1: Up/Dn"), "Right on a voltage line says so (%s)", toast);
    for (int i = 0; i < 12; i++) rep(KEY_UP, 20);
    CHECK(c->y[0] == 100, "stops at +4 div: %d", c->y[0]);
    press(KEY_F4);
    press(KEY_F4);
    press(KEY_F4);
    CHECK(c->line == 0, "six lines, then T1 again");

    // F1-F3 take the arrows back, the cursors stay; F4 returns them (first tap: no step)
    press(KEY_F4);  // T2
    press(KEY_F3);
    CHECK(c->on && sk_focus() == SK_TRIG, "F3: Trigger mode, cursors still on");
    press(KEY_F4);
    CHECK(sk_focus() == SK_ANALYZE && c->line == 1 && strstr(toast, "Cursor T2"), "F4 gives the arrows back, same line (%s)", toast);
    // Back closes them and the arrows return to the mode before
    CHECK(sk_back(toast, sizeof toast) && !c->on && sk_focus() == SK_TRIG && strstr(toast, "Cursors off"), "Back");
    CHECK(!sk_back(toast, sizeof toast), "Back with them off is not ours");
    sk_cursors_set(true);
    press(KEY_F1);
    sk_cursors_set(false);
    CHECK(sk_focus() == SK_SCALE, "turned off while another mode has the arrows: unchanged");

    // A hold takes its tap back: F4 steps a line, the hold leaves it where it was and asks for the menu
    sk_cursors_set(true);
    press(KEY_F4);  // T2 (already in Analyze: sk_cursors_set did it; this steps)
    int line = c->line;
    CHECK(sk_hold(KEY_F4, now, toast, sizeof toast) && c->line == (line + 5) % 6, "F4 hold: step undone, menu next");
    sk_cursors_set(false);
}

static unsigned rescaled;
static void rescale(void) { rescaled++; }

static uint32_t uv_of(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    return c.uv;
}

// The trigger level in rows of the screen, its position on, and one count of the range more
static double level_row(double *count) {
    struct scope_trigger t;
    struct scope_channel c;
    scope_trigger(&t);
    scope_channel(t.source, &c);
    *count = (double)vdiv_step_uv(c.range) / c.uv;
    return (double)t.level_uv / c.probe / c.uv * 25 + c.pos;
}

// Channel > Fine: none under stock's gateware; with one that takes it, the arrows, the range behind the V/div, the
// level's steps, limits and 50 %, positions, and off again
static void test_fine_vdiv(void) {
    struct scope_channel c;
    for (int r = 0; r < 10; r++) CHECK(scope_range_mv(r) * 1000U == vdiv_step_uv((unsigned)r), "vdiv.c's step %d is scope.c's", r);
    scope_set_range_ch(1, 6);
    CHECK(!scope_set_vdiv_vernier(1, true) && !scope_vdiv_vernier(1) && !scope_set_vdiv_uv(1, 2100000) && uv_of(1) == 1000000 &&
              scope_set_vdiv_uv(1, 2000000) && range_of(1) == 7, "stock's: steps only");
    const struct scope_hw *stock = scope_hw;
    static struct scope_hw fine;
    fine = *stock, fine.fine = true, fine.rescale = rescale;
    scope_hw = &fine;
    scope_set_range_ch(1, 6);
    CHECK(scope_set_vdiv_vernier(1, true) && scope_vdiv_vernier(1) && !scope_vdiv_vernier(2), "CH1's alone");
    sk_init();
    press(KEY_F1);
    press(KEY_UP);
    CHECK(uv_of(1) == 1100000 && range_of(1) == 7 && !strcmp(vd(), "1.1V") && !toast[0], "Up from 1 V: %s", vd());
    rescaled = 0;
    memset(regs, 0, sizeof regs);
    press(KEY_UP);
    CHECK(uv_of(1) == 1200000 && rescaled == 1 && regs[0x58] == 0 && regs[0x50] == 0 && regs[0x2D] == 0,
          "within a range only the display changes: %u", rescaled);
    press(KEY_DOWN), press(KEY_DOWN);
    CHECK(uv_of(1) == 1000000 && range_of(1) == 6 && !strcmp(vd(), "1V") && rescaled == 2, "Down: %s", vd());
    press(KEY_DOWN);
    CHECK(uv_of(1) == 990000 && range_of(1) == 6 && !strcmp(vd(), "990mV"), "Down: %s", vd());
    scope_set_vdiv_uv(1, 11000), press(KEY_DOWN), press(KEY_DOWN);
    CHECK(uv_of(1) == 10000 && strstr(toast, "CH1 10mV, limit"), "the smallest (%s)", toast);
    scope_set_vdiv_uv(1, 9900000), press(KEY_UP), press(KEY_UP);
    CHECK(uv_of(1) == 10000000 && strstr(toast, "CH1 10V, limit"), "the largest (%s)", toast);
    CHECK(!scope_set_vdiv_uv(1, 2101000) && !scope_set_vdiv_uv(1, 9900) && !scope_set_vdiv_uv(1, 10100000) && !scope_set_vdiv_uv(3, 1000000),
          "not three digits, or past the limits");
    scope_set_probe(1, 10);
    CHECK(scope_set_vdiv_uv(1, 2350000) && !strcmp(vd(), "23.5V") && range_of(1) == 8, "10X: %s", vd());
    scope_channel(1, &c);
    CHECK(sk_tip_uv(&c) == 23500000 && sk_range_tip_mv(&c) == 50000 && sk_vdiv_fine(&c), "V/div and its range at the tip");
    scope_set_probe(1, 1);

    // The trigger level: whole counts of the range, in steps of about 0.2 div, never off the screen
    struct scope_trigger t;
    scope_set_vdiv_uv(1, 2100000);  // 5 V's counts, 0.2 V each
    scope_set_trigger_uv(0);
    press(KEY_F3), press(KEY_UP);
    scope_trigger(&t);
    CHECK(t.level_uv == 400000, "Up at 2.1 V/div: %ld uV", (long)t.level_uv);
    press(KEY_DOWN), press(KEY_DOWN);
    scope_trigger(&t);
    CHECK(t.level_uv == -400000, "Down: %ld uV", (long)t.level_uv);
    static const uint32_t uvs[] = {1000000, 1100000, 2100000, 4990000, 83000, 10100, 9990000};
    static const int at[] = {0, 20, -33, 100, -100};
    for (unsigned i = 0; i < sizeof uvs / sizeof uvs[0]; i++) {
        for (unsigned k = 0; k < sizeof at / sizeof at[0]; k++) {
            double count;
            CHECK(scope_set_vdiv_uv(1, uvs[i]) && scope_set_pos(1, at[k]), "%u uV", (unsigned)uvs[i]);
            scope_set_trigger_uv(1000000000);
            double top = level_row(&count);
            CHECK(top <= 100.001 && top > 99.999 - count, "%u uV at %d: the highest level on row %.2f", (unsigned)uvs[i], at[k], top);
            scope_set_trigger_uv(-1000000000);
            double low = level_row(&count);
            CHECK(low >= -100.001 && low < -99.999 + count, "%u uV at %d: the lowest on row %.2f", (unsigned)uvs[i], at[k], low);
            CHECK(regs[0x33] == (uint16_t)(int16_t)lround((low - at[k]) / count + at[k]), "its count in the range: %d", (int16_t)regs[0x33]);
            scope_set_pos(1, -100);  // the lowest level goes along no further than the screen
            low = level_row(&count);
            CHECK(low >= -100.001, "moved down: row %.2f", low);
        }
    }
    scope_set_pos(1, 0);

    // Off: the nearest step, by ratio; an arrow from a fine value left by a host goes to the step that way
    static const uint32_t off[][2] = {{1400000, 1000000}, {1420000, 2000000}, {3160000, 2000000}, {3170000, 5000000}, {7000000, 5000000}, {10100, 10000}};
    for (unsigned i = 0; i < sizeof off / sizeof off[0]; i++) {
        scope_set_vdiv_vernier(1, true);
        CHECK(scope_set_vdiv_uv(1, off[i][0]) && scope_set_vdiv_vernier(1, false) && uv_of(1) == off[i][1], "Fine off at %u: %u",
              (unsigned)off[i][0], (unsigned)uv_of(1));
    }
    scope_set_vdiv_uv(1, 1400000);
    CHECK(scope_vdiv_next(1, true) == 2000000 && scope_vdiv_next(1, false) == 1000000, "steps about 1.4 V");
    scope_set_range_ch(1, 6);
    scope_hw = stock;
}

int main(void) {
    test_boot_and_trigger();
    test_sweep_cycle();
    test_scale();
    test_position();
    test_holds();
    test_probe_hold();
    test_cursors();
    test_fine_vdiv();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
