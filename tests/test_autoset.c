// autoset.c on scope.c with a fake FPGA that reports a synthetic signal through the measurement registers (max, min,
// periods, span) from the channel's V/div, position and the timebase the scope runs: what Auto Setup decides, how
// long it takes, what it does with no signal, with a frequency it cannot measure, and when cancelled.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <math.h>

#include "autoset.h"
#include "scope_keys.h"
#include "timebase.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static int failures, checks;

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

// The signal on each channel: peak-peak and offset in volts at the probe tip, one frequency. flicker: the period
// counter alternates between the right periods and a third of them, as the real one did at 200 ns/div and faster.
static struct {
    double hz, vpp[2], off[2];
    bool flicker;
    bool square;  // a square wave of which max and min see only the screen's window, a tenth of a period past its edge
} sig;
static uint32_t now_ms, frame_ms;  // the test's clock; frame_ms > 0: max and min refresh only at each multiple of it
static unsigned reads, screen_i;  // the counter's reads (for the flicker), the screen readout's position

static int clamp127(double v) { return v > 127 ? 127 : v < -127 ? -127 : (int)(v < 0 ? v - 0.5 : v + 0.5); }

void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    if (index == 0x3A) screen_i = 0;
}

// The FPGA samples at `rate` (interpolated: times the factor) and the counter sees the aliased frequency
static double alias_hz(double f, double rate) { return fabs(f - rint(f / rate) * rate); }

static double wave(double t_s) {  // -1 to 1
    if (!sig.square) return sin(6.283185307179586 * sig.hz * t_s);
    double p = sig.hz * t_s + 0.1;
    return p - floor(p) < 0.5 ? 1 : -1;
}

static void window(double *hi, double *lo) {  // what of the wave the 12 divisions show
    *hi = 1;
    *lo = -1;
    double periods = 12.0 * (double)scope_timebase_ns(scope_timebase_applied()) * 1e-9 * sig.hz;
    if (sig.square && periods < 0.4) *lo = 1;
}

static double sample_counts(int k, unsigned tb, double t_s) {  // the signal at t_s seconds into the screen's window
    struct scope_channel c;
    scope_channel(k + 1, &c);
    double cpv = 25.0 / ((double)scope_range_mv(c.range) * c.probe / 1000.0);
    (void)tb;
    return (sig.off[k] + sig.vpp[k] / 2 * wave(t_s)) * cpv + c.pos;
}

uint16_t fpga_read(uint8_t index) {
    if (index == 0x3B || index == 0x4E) return 1;
    unsigned tb = scope_timebase_applied();
    if (index == 0x4B || index == 0x4C) {  // screen readout: one discarded read, then 300 columns
        int k = index == 0x4C ? 1 : 0;
        if (screen_i == 0) {
            screen_i = 1;
            return 0;
        }
        struct timebase_acq a;
        timebase_acq(tb, true, &a);
        bool single = a.count == 300;
        unsigned j = screen_i++ - 1;
        double col = (double)scope_timebase_ns(tb) * 1e-9 / 25;
        double s0, s1;
        if (single) {
            s0 = s1 = sample_counts(k, tb, (double)(j % 300) * col);
        } else {
            unsigned c = (j % 600) / 2;
            s0 = sample_counts(k, tb, (double)c * col);
            s1 = sample_counts(k, tb, (double)(c + 1) * col);
        }
        double v = single ? s0 : (j % 2 ? fmin(s0, s1) : fmax(s0, s1));
        return (uint16_t)(int16_t)clamp127(v);
    }
    int k = index == 0x62 || index == 0x63 || index == 0xD4 || index == 0xDE ? 0
            : index == 0x65 || index == 0x66 || index == 0xD5 || index == 0xDF ? 1 : -1;
    if (k < 0) return 0;
    struct scope_channel c;
    scope_channel(k + 1, &c);
    if (index == 0x62 || index == 0x63 || index == 0x65 || index == 0x66) {
        static uint32_t snap_at = ~0U;  // slow frames: the values of the last frame boundary, as the scope showed
        static int16_t snap[2][2];
        uint32_t at = frame_ms ? now_ms / frame_ms : now_ms;
        if (!frame_ms || at != snap_at) {
            snap_at = at;
            double hi, lo;
            window(&hi, &lo);
            for (int j = 0; j < 2; j++) {
                struct scope_channel cj;
                scope_channel(j + 1, &cj);
                double cpv = 25.0 / ((double)scope_range_mv(cj.range) * cj.probe / 1000.0);
                snap[j][0] = (int16_t)clamp127((sig.off[j] + sig.vpp[j] / 2 * hi) * cpv + cj.pos);
                snap[j][1] = (int16_t)clamp127((sig.off[j] + sig.vpp[j] / 2 * lo) * cpv + cj.pos);
            }
        }
        return (uint16_t)snap[k][index == 0x63 || index == 0x66];
    }
    struct timebase_acq a;
    timebase_acq(tb, true, &a);
    double rate = scope_timebase_rate_hz(tb) * (a.step == 1 ? a.interp : 1U);  // what the FPGA measures on
    double fa = alias_hz(sig.hz, scope_timebase_rate_hz(tb));
    int periods = (int)(12.0 * (double)scope_timebase_ns(tb) * 1e-9 * fa);
    if (sig.vpp[k] <= 0 || periods < 1) return 0;
    int span = (int)(periods * rate / fa);  // samples in them
    if (index == 0xD4 || index == 0xD5) return (uint16_t)(sig.flicker && (reads++ & 1U) ? (periods + 2) / 3 : periods);
    return (uint16_t)span;
}
uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

enum { TB_1US = 7, TB_2US = 8, TB_200US = 14, TB_1MS = 16, TB_5MS = 18, TB_10MS = 19, TB_50MS = 21, TB_100MS = 22 };

static char toast[48];
static uint32_t t_end;

// Starts Auto Setup at 1 ms, CH1 1 V/div, and polls every 20 ms until it finishes; false if it never did
static bool run(uint32_t limit_ms, int cancel_after_ms) {
    uint32_t t = 100000;
    now_ms = t;
    autoset_start(t);
    for (uint32_t t0 = t; t - t0 <= limit_ms; t += 20) {
        now_ms = t;
        if (cancel_after_ms >= 0 && t - t0 >= (uint32_t)cancel_after_ms) {
            autoset_cancel();
            t_end = t - t0;
            return true;
        }
        if (autoset_poll(t, toast, sizeof toast)) {
            t_end = t - t0;
            return true;
        }
    }
    return false;
}

static void fresh(double hz, double vpp1, double off1, double vpp2, double off2, bool ch2) {
    frame_ms = 0;
    sig.square = false;
    scope_init();  // 1 ms, CH1 1 V/div DC, level 480 mV, Auto
    scope_set_probe(1, 1);  // the cases are at 1X (the firmware's default is 10X)
    scope_set_probe(2, 1);
    sk_init();
    scope_set_display(2, ch2);
    scope_set_range_ch(1, 6);
    scope_set_timebase(TB_1MS);
    sig.hz = hz;
    sig.vpp[0] = vpp1;
    sig.off[0] = off1;
    sig.vpp[1] = vpp2;
    sig.off[1] = off2;
}

static int range_of(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    return c.range;
}
static unsigned tb_of(void) {
    struct scope_info si;
    scope_info(&si);
    return si.timebase;
}

static void test_decisions(void) {
    scope_init();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    CHECK(autoset_pick_range(1, -1, 0, 1) == 5, "2 Vpp: 500 mV/div (4 div)");
    CHECK(autoset_pick_range(3.3, 0, 0, 1) == 6, "0-3.3 V: 1 V/div: its top fits the screen");
    CHECK(autoset_pick_range(20, -20, 0, 1) == 9, "40 Vpp: 10 V/div");
    CHECK(autoset_pick_range(200, -200, 0, 1) == 9, "more than the range: the largest");
    CHECK(autoset_pick_range(0.025, -0.025, 0, 1) == 0, "small: the lowest, 10 mV (50 mV over 5 div)");
    CHECK(autoset_pick_range(0.15, -0.15, 0, 1) == 2, "0.3 Vpp: 50 mV/div (6 div)");
    CHECK(autoset_pick_range(0.5, -0.5, 0, 1) == 4, "1 Vpp: 200 mV/div (5 div)");
    CHECK(autoset_pick_range(0.7, -0.7, 0, 1) == 5, "1.4 Vpp: past 6.4 div at 200 mV, so 500 mV");
    CHECK(autoset_pick_range(0.2, -0.2, 0, 10) == 0, "10X probe: 0.4 Vpp at the tip, 10 mV at the BNC shows 100 mV/div");
    CHECK(autoset_pick_range(0.2, -0.2, 0, 1000) == 0 && autoset_pick_range(25000, -25000, 0, 1000) == 9,
          "1000X: the lowest is 10 V/div at the tip; 50 kVpp wants 10 kV/div (6.4 div: 7.8 kV)");
    CHECK(autoset_pick_range(0.2, -0.2, 0, 100) == 0, "100X: the lowest is 1 V/div at the tip, whatever is smaller");
    CHECK(autoset_pick_range(10, -10, 0, 10) == 5, "10X probe: 2 V/div at the tip is 200 mV at the BNC, so 500 mV");
    CHECK(autoset_pick_range(12, 0, 0, 1) == 8, "0-12 V: 5 V/div, its top (2.4 div) fits");
    CHECK(autoset_pick_range(1, -1, -2, 1) == 6, "2 Vpp with the trace 2 div down: 1 V/div, its bottom at -3 div");
    CHECK(autoset_pick_range(2, 0, -3, 1) == 5 && autoset_pick_range(2, 0, 0, 1) == 6,
          "0-2 V 3 div down: 500 mV/div (-3 to +1 div); centred it needs 1 V/div");
    CHECK(autoset_pick_range(1, -1, 3.5, 1) == 6, "a trace near the top: at least a division of room, not 10 V/div");
    CHECK(autoset_pick_timebase(1000, TB_1MS) == TB_200US, "1 kHz: 2.5 periods in 12 div = 208 us/div: 200 us");
    CHECK(autoset_pick_timebase(1e5, TB_1MS) == TB_2US, "100 kHz: 2 us");
    CHECK(autoset_pick_timebase(5, TB_1MS) == TB_50MS, "5 Hz: 50 ms");
    CHECK(autoset_pick_timebase(659, 15) == 15 && autoset_pick_timebase(659, 14) == 14,
          "between two steps the current one stays");
    CHECK(autoset_pick_timebase(1000, TB_200US) == TB_200US, "already right");
    unsigned fine = timebase_of_ns(7), slow = timebase_of_ns(23000000);
    CHECK(timebase_is_fine(fine) && timebase_is_fine(slow), "fine timebases %x %x", fine, slow);
    CHECK(autoset_base_timebase(fine) == TB_1MS && autoset_base_timebase(0) == TB_1MS, "7 ns and 5 ns/div: 1 ms/div");
    CHECK(autoset_base_timebase(slow) == slow && autoset_base_timebase(TB_10MS) == TB_10MS, "23 ms and 10 ms/div stay");
}

static void test_simple(void) {
    fresh(1000, 2, 0, 0, 0, false);
    CHECK(run(10000, -1), "finishes");
    CHECK(!autoset_active(), "no longer active");
    CHECK(range_of(1) == 5 && tb_of() == TB_200US, "1 kHz 2 Vpp: 500 mV, 200 us (%d, %u)", range_of(1), tb_of());
    struct scope_trigger tr;
    scope_trigger(&tr);
    CHECK(tr.source == 1 && tr.sweep == SCOPE_SWEEP_AUTO && scope_trigger_mv() >= -20 && scope_trigger_mv() <= 20,
          "trigger on CH1, Auto, level mid: %d mV", scope_trigger_mv());
    CHECK(strstr(toast, "Auto CH1 500mV") && strstr(toast, "200") && strstr(toast, "1kHz"), "toast: %s", toast);
    CHECK(t_end < 3500, "stable signal: two survey rounds, then two or three, %u ms", (unsigned)t_end);

    fresh(1e5, 3.3, 1.65, 0, 0, false);  // a logic square wave: its top must fit
    CHECK(run(10000, -1) && range_of(1) == 6 && tb_of() == TB_2US, "100 kHz 0-3.3 V: 1 V, 2 us (%d, %u)", range_of(1), tb_of());
    CHECK(scope_trigger_mv() >= 1600 && scope_trigger_mv() <= 1700, "level in the middle: %d mV", scope_trigger_mv());
}

static void test_two_channels(void) {
    fresh(1000, 1, 0, 4, 0.5, true);  // CH2 boots at 100 mV/div, too small for its signal: it clips first
    CHECK(run(10000, -1), "finishes");
    CHECK(range_of(1) == 4 && range_of(2) == 6, "CH1 200 mV, CH2 1 V (%d, %d)", range_of(1), range_of(2));
    struct scope_trigger tr;
    scope_trigger(&tr);
    CHECK(tr.source == 1 && strstr(toast, "Auto CH1"), "CH1 stays the trigger source, it has a signal: %d (%s)", tr.source, toast);
    CHECK(scope_trigger_mv() >= -20 && scope_trigger_mv() <= 20, "its middle, 0 V: %d mV", scope_trigger_mv());

    fresh(1000, 1, 0, 4, 0.5, true);  // the user triggers on CH2: it stays, though CH1 is not the larger one here
    scope_set_source(2);
    CHECK(run(10000, -1), "finishes");
    scope_trigger(&tr);
    CHECK(tr.source == 2 && strstr(toast, "CH2"), "CH2 selected and with a signal: it triggers (%d, %s)", tr.source, toast);
    CHECK(scope_trigger_mv() >= 460 && scope_trigger_mv() <= 540, "its middle, 0.5 V: %d mV", scope_trigger_mv());

    fresh(1000, 4, 0.5, 1, 0, true);  // the smaller channel selected: still the user's
    scope_set_source(2);
    CHECK(run(10000, -1), "finishes");
    scope_trigger(&tr);
    CHECK(tr.source == 2 && strstr(toast, "CH2"), "the smaller channel stays the source (%d, %s)", tr.source, toast);

    fresh(1000, 2, 0, 0, 0, true);  // CH2 selected but flat: the source moves to the channel with the signal
    scope_set_source(2);
    CHECK(run(10000, -1), "finishes");
    scope_trigger(&tr);
    CHECK(tr.source == 1 && strstr(toast, "CH1"), "a flat source gives way to CH1 (%d, %s)", tr.source, toast);

    fresh(1000, 0, 0, 2, 0, true);  // CH1 selected but flat: the source moves to CH2
    CHECK(run(10000, -1), "finishes");
    scope_trigger(&tr);
    CHECK(tr.source == 2 && strstr(toast, "CH2"), "a flat CH1 gives way to CH2 (%d, %s)", tr.source, toast);

    fresh(1000, 2, 0, 0, 0, false);  // CH2 off: the source is CH1 whatever was asked
    scope_set_source(2);
    CHECK(run(10000, -1), "finishes");
    scope_trigger(&tr);
    CHECK(tr.source == 1, "CH2 off: CH1 (%d)", tr.source);
}

static void test_clipped_and_slow(void) {
    fresh(50, 40, 0, 0, 0, false);  // far too big at 1 V/div, and too slow for 1 ms/div
    CHECK(run(15000, -1), "finishes");
    CHECK(range_of(1) == 9 && tb_of() == TB_5MS, "50 Hz 40 Vpp: 10 V, 5 ms (%d, %u)", range_of(1), tb_of());
    CHECK(t_end < 6000, "%u ms", (unsigned)t_end);

    fresh(5, 2, 0, 0, 0, false);  // needs the ladder up to 100 ms before a frequency shows
    CHECK(run(15000, -1) && range_of(1) == 5 && tb_of() == TB_50MS, "5 Hz: 50 ms (%u, %s)", tb_of(), toast);
    CHECK(t_end < 12000, "within the timeout: %u ms", (unsigned)t_end);
}

static void test_no_signal(void) {
    fresh(1000, 0, 0, 0, 0, false);
    scope_set_trigger_mv(1200);
    CHECK(scope_trigger_mv() != 0, "starts off 0 V: %d", scope_trigger_mv());
    CHECK(run(10000, -1), "finishes");
    CHECK(strstr(toast, "no signal") && range_of(1) == 6 && tb_of() == TB_1MS, "settings as they were (%s, %d, %u)", toast,
          range_of(1), tb_of());
    struct scope_trigger tr;
    scope_trigger(&tr);
    CHECK(tr.sweep == SCOPE_SWEEP_AUTO && scope_trigger_mv() == 0, "level to 0 V, not the old one: %d", scope_trigger_mv());

    fresh(1000, 0.0005, 0, 0, 0, false);  // half a mV: under 3 counts even at 10 mV/div (1.25)
    CHECK(run(10000, -1) && strstr(toast, "no signal"), "a hair of noise: %s", toast);
    CHECK(range_of(1) == 6 && tb_of() == TB_1MS && !autoset_active(), "searched down, then restored (%d, %u)",
          range_of(1), tb_of());
    CHECK(t_end < 6500, "the search is bounded: %u ms", (unsigned)t_end);
}

// A signal too small for the range it starts on: 20 mVpp is half a count at 1 V/div
static void test_small_signal(void) {
    fresh(1000, 0.02, 0, 0, 0, false);
    CHECK(run(15000, -1) && !strstr(toast, "no signal"), "found by searching down: %s", toast);
    CHECK(range_of(1) == 0 && tb_of() == TB_200US, "20 mVpp: 10 mV/div, 200 us (%d, %u)", range_of(1), tb_of());
    CHECK(strstr(toast, "CH1 10mV") && strstr(toast, "1kHz"), "toast: %s", toast);
    fresh(1000, 0.02, 0, 0, 0, false);
    frame_ms = 2000;
    CHECK(run(15000, -1) && range_of(1) == 0, "slow frames, CH1 20 mVpp (%d, %s)", range_of(1), toast);
    fresh(1000, 0.004, 0, 0, 0, false);  // 4 mVpp: 50 mV/div sees 2 counts, 10 mV/div 10
    CHECK(run(15000, -1) && range_of(1) == 0, "4 mVpp: the second look, 10 mV/div (%d)", range_of(1));
    fresh(1000, 0, 0, 0.01, 0, true);  // 10 mVpp on CH2 only, at its boot position of -2 div, CH1 empty
    scope_set_range_ch(2, 6);
    frame_ms = 2000;  // the scope's max and min stayed those of the old range for 300 ms after a change at 1 ms/div
    CHECK(run(15000, -1) && !strstr(toast, "no signal") && range_of(2) == 0, "CH2 10 mVpp: %s (%d)", toast, range_of(2));
    CHECK(range_of(1) == 6, "the empty CH1 is back at its 1 V/div, not left at the search range (%d)", range_of(1));
    fresh(1000, 0.02, 0, 0.5, 0, true);  // CH2 has a signal: no search, CH1 (none seen) stays
    CHECK(run(15000, -1) && range_of(1) == 6 && range_of(2) >= 3, "CH1 kept, CH2 not searched down (%d, %d)", range_of(1),
          range_of(2));
}

static void test_unmeasurable_frequency(void) {
    fresh(0.5, 2, 0, 0, 0, false);  // below the 2 Hz the measurement reports
    CHECK(run(AUTOSET_TIMEOUT_MS, -1), "finishes within the timeout");
    CHECK(t_end < AUTOSET_TIMEOUT_MS, "%u ms", (unsigned)t_end);
    CHECK(range_of(1) == 5 && tb_of() == TB_1MS && strstr(toast, "CH1") && !strstr(toast, "Hz"),
          "V/div set, timebase back where it was, no frequency (%d, %u, %s)", range_of(1), tb_of(), toast);
    fresh(0.5, 2, 0, 0, 0, false);
    scope_set_timebase(TB_5MS);  // a full ladder: the rounds end on it, not on its last step
    CHECK(run(AUTOSET_TIMEOUT_MS + 3000, -1) && tb_of() == TB_5MS, "0.5 Hz from 5 ms/div: back there (%u, %s)", tb_of(), toast);
}

// A signal the counter at 1 ms/div (500 kS/s) takes for something slow: the survey at 100 ns and 2 us/div sees it
static void test_fast_signals(void) {
    static const struct {
        double hz;
        unsigned tb;  // expected: about 2.5 periods in 12 divisions, never 5 ns
        bool flicker;
    } cases[] = {
        {39.9994e6, 1, false}, {39.9994e6, 1, true},  // 10 ns; the scope read 600 Hz at 1 ms/div
        {32e6, 1, false}, {30e6, 1, false}, {30e6, 1, true},  // 10 ns: 3.6 periods of 30 MHz
        {25e6, 1, false}, {15e6, 1, false}, {10e6, 2, false},  // 20 ns at 10 MHz
        {2e6, 4, false},                    // 100 ns
        {1e6, 5, false},                    // 200 ns: 1 MHz aliases to 0 at 1 ms
        {450e3, 6, false},                  // 500 ns: 450 kHz reads 50 kHz at 1 ms
        {200e3, 7, false},                  // 1 us
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        fresh(cases[i].hz, 0.8, 0, 0, 0, false);
        sig.flicker = cases[i].flicker;
        CHECK(run(AUTOSET_TIMEOUT_MS, -1), "%g Hz: finishes", cases[i].hz);
        CHECK(tb_of() == cases[i].tb && range_of(1) == 4, "%g Hz: timebase %u, 200 mV (%u, %d, %s)", cases[i].hz,
              cases[i].tb, tb_of(), range_of(1), toast);
        CHECK(strstr(toast, "Hz") != NULL && t_end < 3500, "%g Hz: frequency in the toast (%s), %u ms", cases[i].hz, toast,
              (unsigned)t_end);
        sig.flicker = false;
    }
    fresh(40e6, 0.8, 0, 0, 0, false);
    CHECK(run(AUTOSET_TIMEOUT_MS, -1) && strstr(toast, "40MHz"), "40 MHz named: %s", toast);
    fresh(30e6, 0.8, 0, 0, 0, false);
    CHECK(run(AUTOSET_TIMEOUT_MS, -1) && strstr(toast, "30MHz"), "30 MHz named: %s", toast);
}

// The owner's HDS242S (2026-12-25): the probe compensation signal wasn't found from 5 ns/div, only from slower ones
static void test_from_any_timebase(void) {
    static const struct {
        double hz;
        unsigned tb;
    } cases[] = {{1000, TB_200US}, {50, TB_5MS}, {5, TB_50MS}, {20e3, 10}, {300e3, 6}};
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        for (unsigned tb = 0; tb < scope_timebase_count(); tb++) {
            if (scope_timebase_ns(tb) > 100000000U) break;
            if (cases[i].hz < 42 && tb < 20) continue;  // slower than 42 Hz: only from a timebase that shows an edge
            fresh(cases[i].hz, 3.3, 1.65, 0, 0, false);
            sig.square = true;
            scope_set_timebase(tb);
            CHECK(run(AUTOSET_TIMEOUT_MS, -1) && !strstr(toast, "no signal"), "%g Hz from timebase %u: %s", cases[i].hz, tb, toast);
            struct scope_info si;
            scope_info(&si);
            CHECK(range_of(1) == 6 && si.timebase == autoset_pick_timebase(cases[i].hz, si.timebase),
                  "%g Hz from timebase %u: 1 V/div, about timebase %u (%d, %u)", cases[i].hz, tb, cases[i].tb, range_of(1), tb_of());
        }
    }
    fresh(1000, 0.02, 0, 0, 0, false);  // small as well: the V/div search looks at a timebase that shows it
    sig.square = true;
    scope_set_timebase(0);
    CHECK(run(AUTOSET_TIMEOUT_MS, -1) && range_of(1) == 0 && tb_of() == TB_200US, "20 mVpp from 5 ns/div (%d, %u, %s)",
          range_of(1), tb_of(), toast);
    fresh(1000, 0, 0, 0, 0, false);  // nothing there: the user's timebase comes back
    scope_set_timebase(0);
    CHECK(run(AUTOSET_TIMEOUT_MS, -1) && strstr(toast, "no signal") && tb_of() == 0 && range_of(1) == 6,
          "no signal from 5 ns/div: as it was (%d, %u)", range_of(1), tb_of());
}

static void test_cancel(void) {
    fresh(50, 40, 0, 0, 0, false);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    CHECK(run(15000, 700), "cancelled while it was still working");
    CHECK(!autoset_active(), "not active");
    CHECK(range_of(1) == 6 && tb_of() == TB_1MS, "ranges and timebase restored (%d, %u)", range_of(1), tb_of());
    struct scope_trigger tr;
    scope_trigger(&tr);
    CHECK(tr.sweep == SCOPE_SWEEP_NORMAL, "sweep restored");
    CHECK(!autoset_poll(1, toast, sizeof toast), "nothing more to do");

    fresh(1000, 2, 0, 0, 0, false);
    autoset_start(0);
    CHECK(autoset_active() && autoset_progress() == 0, "starts at 0");
    autoset_poll(150, toast, sizeof toast);
    CHECK(autoset_progress() >= 100 && autoset_progress() <= 950, "progress moves: %d", autoset_progress());
    autoset_cancel();
}

int main(void) {
    test_decisions();
    test_simple();
    test_two_channels();
    test_clipped_and_slow();
    test_no_signal();
    test_small_signal();
    test_unmeasurable_frequency();
    test_fast_signals();
    test_from_any_timebase();
    test_cancel();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
