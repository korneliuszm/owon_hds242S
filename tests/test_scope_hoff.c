// scope.c's horizontal position on a fake FPGA (zeroed record: the fallbacks): running 15/17, the time kept over
// timebase changes, rolling, the stopped pan (1C, 60, 61, 11) and what waits for Run. Numbers:
// docs/re/horizontal-position.md (emulated stock); the formulas themselves are test_timebase's.
#include <stdarg.h>
#include <stdio.h>

#include "scope.h"
#include "timebase.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static int failures, checks;

void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) { return index == 0x3B || index == 0x4E ? 1 : 0; }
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

static uint32_t r32(uint8_t r) { return regs[r] | (uint32_t)regs[r + 1] << 16; }

enum { TB_5NS = 0, TB_5US = 9, TB_500US = 15, TB_1MS = 16, TB_100MS = 22 };

static void test_running(void) {
    scope_init();  // 1 ms, CH1 only
    CHECK(scope_hoff() == 0 && r32(0x15) == 4031 && r32(0x17) == 4033, "boot: 15/17 %u/%u", (unsigned)r32(0x15),
          (unsigned)r32(0x17));
    CHECK(scope_set_hoff(25), "1 div is within the limits");
    CHECK(r32(0x15) == 3531 && r32(0x17) == 4533 && regs[0x10] == 1, "+1 div at 1 ms: %u/%u", (unsigned)r32(0x15),
          (unsigned)r32(0x17));
    CHECK(r32(0x1C) == 0x3E7, "the window stays: 1C %X", (unsigned)r32(0x1C));
    CHECK(!scope_set_hoff(-1000) && scope_hoff() == -200, "clamped to -8 div: %d", (int)scope_hoff());
    CHECK(r32(0x15) == 8031 && r32(0x17) == 33, "-8 div: %u/%u", (unsigned)r32(0x15), (unsigned)r32(0x17));
    CHECK(!scope_set_hoff(100000000) && scope_hoff() == 250000, "upper limit %d", (int)scope_hoff());
    CHECK(r32(0x15) == 0 && r32(0x17) == 5004033, "5 M samples of delay: %u/%u", (unsigned)r32(0x15), (unsigned)r32(0x17));
    scope_set_hoff(25);
    CHECK(scope_hoff_step(-1) && scope_hoff() == 24 && r32(0x15) == 3551, "step down: %d, 15 %u", (int)scope_hoff(),
          (unsigned)r32(0x15));
    scope_set_hoff(25);

    // The trigger time stays over timebase changes: 1 ms -> 500 us doubles the columns, 5 us multiplies by 200
    scope_set_timebase(TB_500US);
    CHECK(scope_hoff() == 50, "500 us: %d columns", (int)scope_hoff());
    scope_set_timebase(TB_5US);
    CHECK(scope_hoff() == 5000, "5 us: %d columns", (int)scope_hoff());
    scope_set_timebase(TB_1MS);
    CHECK(scope_hoff() == 25 && r32(0x15) == 3531, "back at 1 ms: %d, 15 %u", (int)scope_hoff(), (unsigned)r32(0x15));
    scope_set_timebase(TB_5NS);  // 25 columns of 40 us are 5,000,000 columns of 200 ps
    CHECK(scope_hoff() == 5000000, "5 ns: %d", (int)scope_hoff());
    scope_set_timebase(TB_1MS);
    scope_set_hoff(250000);  // 10 ms of delay is 5e10 columns at 5 ns: clamped there, the time kept
    scope_set_timebase(TB_5NS);
    CHECK(scope_hoff() == 100000000, "5 ns, clamped: %d", (int)scope_hoff());
    scope_set_timebase(TB_1MS);
    CHECK(scope_hoff() == 250000, "the time survived the clamp: %d", (int)scope_hoff());
    scope_set_hoff(25);

    // Interpolated timebases move 24 too
    scope_set_timebase(TB_5NS);
    scope_set_hoff(0);
    uint16_t r24_0 = regs[0x24];
    scope_set_hoff(1);
    CHECK(regs[0x24] == r24_0, "24 stays at the fallback with a zeroed record: %04X %04X", r24_0, regs[0x24]);
    CHECK(r32(0x15) == 4030 && r32(0x17) == 4034, "5 ns, +1 column: %u/%u", (unsigned)r32(0x15), (unsigned)r32(0x17));
    scope_set_timebase(TB_1MS);
    scope_set_hoff(0);
}

static void test_roll(void) {
    scope_set_hoff(25);
    scope_set_timebase(TB_100MS);
    CHECK(scope_hoff_rolling() && scope_hoff() == 50, "roll forces 50: %d", (int)scope_hoff());
    CHECK(r32(0x15) == 4031 && r32(0x17) == 4033, "roll writes the h = 0 counts: %u/%u", (unsigned)r32(0x15),
          (unsigned)r32(0x17));
    regs[0x15] = 0x1234;
    CHECK(scope_set_hoff(100) && scope_hoff() == 100 && regs[0x15] == 0x1234, "SCPI only stores: %d", (int)scope_hoff());
    CHECK(!scope_hoff_step(1), "keys do nothing");
    // C5: a value past the limits is clamped like the others, so `4 * scope_hoff()` (:HORizontal:OFFSet?) fits 32 bits
    int32_t lo, hi;
    timebase_hlimits(TB_100MS, true, TIMEBASE_DEPTH, &lo, &hi);
    CHECK(!scope_set_hoff(2000000000) && scope_hoff() == hi, "roll: +2e9 kept at %d, not %d", (int)hi, (int)scope_hoff());
    CHECK(!scope_set_hoff(-2000000000) && scope_hoff() == lo, "roll: -2e9 kept at %d, not %d", (int)lo, (int)scope_hoff());
    CHECK((int64_t)scope_hoff() * 4 <= INT32_MAX && (int64_t)scope_hoff() * 4 >= INT32_MIN, "the reply's x4 fits 32 bits");
    CHECK(scope_set_hoff(hi) && scope_hoff() == hi && scope_set_hoff(lo) && scope_hoff() == lo, "the limits themselves are kept");
    CHECK(scope_set_hoff(100) && scope_hoff() == 100, "and 100 again: %d", (int)scope_hoff());
    CHECK(scope_hoff_setting() == 0, "25 columns of 1 ms are 0.25 of 100 ms's: %d", (int)scope_hoff_setting());
    scope_set_timebase(TB_1MS);
    CHECK(!scope_hoff_rolling() && scope_hoff() == 25, "out of roll: %d", (int)scope_hoff());
}

static void test_pan(void) {
    scope_set_hoff(0);
    scope_run(false);
    regs[0x11] = 0;
    CHECK(scope_set_hoff(25) && r32(0x1C) == 1499 && regs[0x60] == 0 && regs[0x61] == 299 && regs[0x11] == 1,
          "+1 div: 1C %d 60 %u 61 %u 11 %u", (int)r32(0x1C), regs[0x60], regs[0x61], regs[0x11]);
    scope_set_hoff(-100);
    CHECK((int32_t)r32(0x1C) == -1000 && regs[0x60] == 51 && regs[0x61] == 299, "-4 div: 1C %d 60 %u 61 %u",
          (int)r32(0x1C), regs[0x60], regs[0x61]);
    scope_set_hoff(175);
    CHECK(r32(0x1C) == 4499 && regs[0x60] == 0 && regs[0x61] == 175, "+7 div: 1C %d 60 %u 61 %u", (int)r32(0x1C),
          regs[0x60], regs[0x61]);
    CHECK(!scope_set_hoff(1000) && scope_hoff() == 200 && r32(0x1C) == 4999 && regs[0x61] == 150,
          "+8 div (the end): %d, 1C %d 61 %u", (int)scope_hoff(), (int)r32(0x1C), regs[0x61]);
    CHECK(!scope_set_hoff(-1000) && scope_hoff() == -199 && (int32_t)r32(0x1C) == -2981 && regs[0x60] == 150,
          "-7.96 div (the start): %d, 1C %d 60 %u", (int)scope_hoff(), (int)r32(0x1C), regs[0x60]);
    struct scope_window w;
    scope_window(&w);
    CHECK(w.start == -2981 + w.shift + 7 * (int32_t)w.step - 5, "the deep read follows the pan: %d", (int)w.start);
    scope_set_hoff(25);
    scope_run(true);  // a full setup at the panned offset
    CHECK(r32(0x1C) == 0x3E7 && r32(0x15) == 3531, "Run: 1C %X 15 %u", (unsigned)r32(0x1C), (unsigned)r32(0x15));

    // A capture taken at +1 div, panned back to the centre: the window moves by -25 columns
    scope_run(false);
    scope_set_hoff(0);
    CHECK(r32(0x1C) == 999 - 500, "capture at +1 div, pan to 0: 1C %d", (int)r32(0x1C));
    CHECK(scope_hoff_shown() == 0 && !scope_hoff_pending(), "shown %d", (int)scope_hoff_shown());

    // Not on a stored record: a timebase change while stopped, and the interpolated 5 ns
    scope_set_timebase(TB_500US);
    regs[0x1C] = 0x77;
    scope_set_hoff(10);
    CHECK(regs[0x1C] == 0x77 && scope_hoff_pending(), "after a timebase change the pan waits for Run");
    scope_run(true);
    CHECK(!scope_hoff_pending() && r32(0x1C) == 0x3E7, "Run applies it");
    scope_set_timebase(TB_5NS);
    scope_set_hoff(0);
    scope_run(false);
    regs[0x1C] = 0x77;
    scope_set_hoff(5);
    CHECK(regs[0x1C] == 0x77 && scope_hoff_pending() && scope_hoff_shown() == 0, "5 ns stopped: waits for Run");
    scope_run(true);
    CHECK(!scope_hoff_pending() && scope_hoff_shown() == 5, "applied at Run: shown %d", (int)scope_hoff_shown());
    scope_set_timebase(TB_1MS);
    scope_set_hoff(0);
}

static void test_ch2(void) {
    scope_set_hoff(-200);
    scope_set_display(2, true);  // 125 MS/s at 1 ms is the same: limits unchanged
    CHECK(scope_hoff() == -200, "CH2 on at 1 ms: %d", (int)scope_hoff());
    scope_set_timebase(TB_5NS);  // two channels: 125 MS/s, f0 = 0.025: the lower limit is -160000
    CHECK(scope_hoff() == -160000, "-8 ms at 5 ns, two channels (f0 = 0.025): %d", (int)scope_hoff());
    scope_set_display(2, false);
    CHECK(scope_hoff() == -80000, "one channel (f0 = 0.05): %d", (int)scope_hoff());
    scope_set_timebase(TB_1MS);
    scope_set_hoff(0);
}

// Timebase > Trig point: the place on the screen stays through every timebase, with one channel and two; a position
// set on top of it stays a time, counted from that place
static void test_tref(void) {
    static const struct { enum scope_tref r; int col; } at[] = {{SCOPE_TREF_LEFT, 120}, {SCOPE_TREF_RIGHT, -120}, {SCOPE_TREF_CENTER, 0}};
    CHECK(scope_tref() == SCOPE_TREF_CENTER, "the default is the centre");
    for (unsigned i = 0; i < 3; i++) {
        scope_set_hoff(30);
        scope_set_tref(at[i].r);
        CHECK(scope_tref() == at[i].r && scope_hoff() == at[i].col && scope_hoff_shown() == at[i].col, "%u: moved to %d", i, (int)scope_hoff());
        CHECK(r32(0x15) == (uint32_t)(4031 - 20 * at[i].col) && r32(0x17) == (uint32_t)(4033 + 20 * at[i].col), "%u: 15/17 %u/%u", i,
              (unsigned)r32(0x15), (unsigned)r32(0x17));
        scope_set_roll(SCOPE_ROLL_OFF);  // the slow timebases trigger too
        for (int two = 0; two < 2; two++) {
            scope_set_display(2, two);
            for (unsigned t = 0; t < scope_timebase_count(); t++) {
                scope_set_timebase(t);
                CHECK(scope_hoff() == at[i].col && scope_hoff_shown() == at[i].col, "%u, %d channels, timebase %u: %d", i, two + 1, t, (int)scope_hoff());
            }
        }
        scope_set_display(2, false);
        scope_set_roll(SCOPE_ROLL_AUTO);
        scope_set_timebase(TB_1MS);

        scope_set_hoff(at[i].col + 25);  // 1 ms later: 50 columns at 500 us, from the place
        scope_set_timebase(TB_500US);
        CHECK(scope_hoff() == at[i].col + 50, "%u: 500 us %d", i, (int)scope_hoff());
        scope_set_timebase(TB_1MS);
        CHECK(scope_hoff() == at[i].col + 25, "%u: back %d", i, (int)scope_hoff());
        scope_hoff_restore(at[i].col + 25);  // the stored setting, as at boot
        scope_set_timebase(TB_500US);
        CHECK(scope_hoff() == at[i].col + 50, "%u: restored, 500 us %d", i, (int)scope_hoff());
        scope_hoff_home();
        CHECK(scope_hoff() == at[i].col, "%u: home %d", i, (int)scope_hoff());
        scope_set_timebase(TB_1MS);
        CHECK(scope_hoff() == at[i].col, "%u: home stays %d", i, (int)scope_hoff());
    }

    // Rolling: nothing moves until the roll ends. Stopped: the stored record pans
    scope_set_timebase(TB_100MS);
    regs[0x15] = 0x1234;
    scope_set_tref(SCOPE_TREF_LEFT);
    CHECK(regs[0x15] == 0x1234 && scope_hoff() == 50 && scope_tref() == SCOPE_TREF_LEFT, "rolling: 15 %X, %d", regs[0x15], (int)scope_hoff());
    scope_set_timebase(TB_1MS);
    CHECK(scope_hoff() == 120 && r32(0x15) == 4031 - 2400, "after the roll: %d", (int)scope_hoff());
    scope_set_tref(SCOPE_TREF_CENTER);
    scope_run(false);
    scope_set_tref(SCOPE_TREF_RIGHT);
    CHECK(scope_hoff_shown() == -120 && !scope_hoff_pending() && r32(0x15) == 4031, "stopped: panned to %d", (int)scope_hoff_shown());
    scope_run(true);
    CHECK(r32(0x15) == 4031 + 2400, "Run: taken there, 15 %u", (unsigned)r32(0x15));
    scope_set_tref(SCOPE_TREF_CENTER);
}

int main(void) {
    test_running();
    test_roll();
    test_pan();
    test_ch2();
    test_tref();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
