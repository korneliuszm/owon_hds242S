// scope.c's screen readout on a fake FPGA: one value per column at 100 ns/div and faster (the other 300 reads repeat
// them on the scope) comes out as 300 (v, v) pairs, and the frequency and rate measurements at the fast timebases.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>

#include "scope.h"
#include "timebase.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static int failures, checks;
static unsigned reads;      // screen reads since 0x3A
static double sine_cols;    // the fake signal's period in columns; 0: a ramp (value = read number)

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

void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    if (index == 0x3A) reads = 0;
}

// The period counter: (periods, span) of 30 MHz at 500 ns/div (180 periods in 1500 samples), and with `flicker` two
// reads in five far off, as the scope gave at 500 ns/div (12 of 30 reads, 2026-11-30)
static bool flicker;
static unsigned ctr_reads, bad_reads;

uint16_t fpga_read(uint8_t index) {
    if (index == 0xD4 || index == 0xDE) {
        bool bad = flicker && (ctr_reads % 5 == 1 || ctr_reads % 5 == 3);
        if (index == 0xD4) {
            bad_reads += bad;
            ctr_reads++;
            return (uint16_t)(bad ? 31 + ctr_reads : 180);
        }
        return 1500;
    }
    if (index == 0x3B || index == 0x4E) return 1;
    if (index == 0x62) return sine_cols > 0 ? 20 : 0;
    if (index == 0x63) return sine_cols > 0 ? (uint16_t)-20 : 0;
    if (index != 0x4B) return 0;
    unsigned r = reads++;
    if (r == 0) return 0xFF;  // the discarded read
    unsigned c = (r - 1) % 300;  // 300 values, then the same again, as the FPGA at 100 ns/div
    if (sine_cols > 0) return (uint16_t)(int16_t)lrint(20 * sin(6.283185307179586 * c / sine_cols));
    return (uint16_t)(c + 1);
}

uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static int8_t buf[SCOPE_SCREEN_POINTS];

static void test_readout(void) {
    scope_init();
    sine_cols = 0;
    scope_set_timebase(4);  // 100 ns: 300 values
    CHECK(scope_read_screen(1, buf, SCOPE_SCREEN_POINTS) == 600, "600 bytes");
    bool pairs = true;
    for (int i = 0; i < 300; i++) pairs &= buf[2 * i] == (int8_t)(i + 1) && buf[2 * i + 1] == (int8_t)(i + 1);
    CHECK(pairs, "100 ns: every value twice, the screen once (%d %d %d %d)", buf[0], buf[1], buf[2], buf[3]);
    struct scope_window w;
    scope_window(&w);
    CHECK(w.columns == 300 && w.step == 1, "100 ns window: %u columns, step %u", (unsigned)w.columns, (unsigned)w.step);
    CHECK(w.start == 3849 - 46 + 4, "100 ns: column 0 is sample 3807 in the record (measured): %d", (int)w.start);
    scope_set_timebase(5);  // 200 ns: 600 values, read as they come
    CHECK(scope_read_screen(1, buf, SCOPE_SCREEN_POINTS) == 600, "600 bytes");
    bool plain = true;
    for (int i = 0; i < 600; i++) plain &= buf[i] == (int8_t)((i % 300) + 1);
    CHECK(plain, "200 ns: as the FPGA gives them (%d %d %d)", buf[0], buf[1], buf[2]);
    scope_window(&w);
    CHECK(w.columns == 300 && w.step == 2, "200 ns window: %u columns, step %u", (unsigned)w.columns, (unsigned)w.step);
    CHECK(w.start == 3699 - 49 + 9, "200 ns: 1C + 22 + 7 x 2 - 5, as deepcheck window found: %d", (int)w.start);
}

// Where a column is under a sample, the window's 1/65536 map puts the capture's trigger sample at column 148 - h (x 160 - h).
// The same rule gives the starts measured with whole samples a column, to a quarter of a sample: that is its evidence.
static void test_interpolated(void) {
    struct scope_window w;
    static const int32_t hs[] = {0, 37, -140, 400};
    scope_set_display(2, false);
    scope_set_hoff(0);
    for (unsigned tb = 4; tb <= 6; tb++) {  // 100, 200 and 500 ns/div, one channel: exact on the scope (deepcheck window)
        scope_set_timebase(tb);
        scope_window(&w);
        CHECK(w.col16 == 0 && fabs(w.trig - 148.0 * w.step - w.start) <= 0.26, "%s: start %d, by the trigger %.2f",
              timebase_name(tb), (int)w.start, w.trig - 148.0 * w.step);
    }
    for (int two = 0; two < 2; two++) {
        scope_set_display(2, two);
        for (unsigned tb = 0; tb <= 5; tb++) {
            CHECK(scope_set_timebase(tb), "timebase %u", tb);
            for (unsigned k = 0; k < 4; k++) {
                CHECK(scope_set_hoff(hs[k]), "offset %d", (int)hs[k]);
                for (int stopped = 0; stopped < 2; stopped++) {
                    scope_run(!stopped);
                    scope_poll();
                    scope_window(&w);
                    double per = w.rate_hz * (double)timebase_ns(tb) * 1e-9 / 25;
                    if (per > 0.99) {
                        CHECK(w.col16 == 0, "%s, %d channels: whole samples", timebase_name(tb), two + 1);
                        continue;
                    }
                    double at = ((double)w.trig * 65536 - (double)w.start16) / w.col16;
                    CHECK(fabs(w.col16 / 65536.0 / per - 1) < 1e-3 && fabs(at - (148 - hs[k])) < 0.02,
                          "%s, %d channels, offset %d: %.4f samples a column, want %.4f; the trigger at column %.3f",
                          timebase_name(tb), two + 1, (int)hs[k], w.col16 / 65536.0, per, at);
                }
                scope_run(true);
            }
            scope_set_hoff(0);
        }
    }
    scope_set_display(2, false);
}

static void test_measure(void) {
    scope_init();
    struct scope_meas m;
    // 40 MHz is 6.25 columns at 100 ns/div, 31.25 at 20 ns/div, 125 at 5 ns/div (the real readouts, 2026-11-30)
    static const struct {
        unsigned tb;
        double cols, rate;
    } c[] = {{4, 6.25, 250e6}, {2, 31.25, 1.25e9}, {0, 125.0, 5e9}};
    for (unsigned i = 0; i < 3; i++) {
        scope_set_timebase(c[i].tb);
        sine_cols = c[i].cols;
        scope_measure(1, &m);
        CHECK(fabs(m.scr_hz / 40e6 - 1) < 0.02, "%s: screen frequency %g Hz", timebase_name(c[i].tb), m.scr_hz);
        CHECK(m.rate_hz == c[i].rate, "%s: counter rate %g, want %g", timebase_name(c[i].tb), m.rate_hz, c[i].rate);
    }
    scope_set_timebase(9);  // 5 us: not measured on the screen (the counter is exact there), rate as sampled
    scope_measure(1, &m);
    CHECK(m.scr_hz == 0 && m.rate_hz == 125e6, "5 us: no screen frequency, 125 MS/s (%g, %g)", m.scr_hz, m.rate_hz);
    scope_set_timebase(22);  // 100 ms rolls: the screen readout isn't a window of time
    scope_measure(1, &m);
    CHECK(m.scr_hz == 0, "roll: none");
}

// 30 MHz at 500 ns/div: 40 % of the counter's reads are far off; the group that agrees is what scope_measure gives
static void test_counter_flicker(void) {
    scope_init();
    struct scope_meas m;
    scope_set_timebase(6);  // 500 ns
    sine_cols = 0;
    flicker = true;
    ctr_reads = bad_reads = 0;
    unsigned wrong = 0;
    for (int i = 0; i < 30; i++) {
        scope_measure(1, &m);
        wrong += m.periods != 180 || m.span != 1500;
    }
    CHECK(bad_reads >= 10 && wrong == 0, "%u bad reads in all, %u wrong results of 30", bad_reads, wrong);
    flicker = false;
    ctr_reads = 0;
    scope_set_timebase(7);  // other settings: the old reads are forgotten, a new group
    scope_measure(1, &m);
    CHECK(m.periods == 180 && m.span == 1500 && ctr_reads == 3, "a clean counter: %u reads", ctr_reads);
}

int main(void) {
    test_readout();
    test_interpolated();
    test_measure();
    test_counter_flicker();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
