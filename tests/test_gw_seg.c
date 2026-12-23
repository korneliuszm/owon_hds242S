// Segments (Acquire > Segments), scope.c and scope_hw_fh.c on our gateware's Verilated core, on the quick model: bursts at
// known times, each of its own height, so that every segment's trigger time, place and contents say which burst it holds:
// as a Single, as a ring that went round many times, read while they run, one shown after the other and all at once.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deepread.h"
#include "gw_model.h"
#include "test_rand.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static bool older;  // FEATURES reads without segments
uint16_t fpga_read(uint8_t index) { return index == 0x0F && older ? gw_read(index) & 0x9FU : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (older) CHECK(index != 0x23 && !(index == 0x11 && (value & 0x100)));
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---- the ADC: from -40 counts up to a burst's own height within 8 clocks, and back ----

static double gap = 9001.3;  // clocks from one burst to the next
static double width = 600;
static uint64_t from;        // bursts begin here, and none after `count` of them (0: for ever)
static unsigned count;
#define HEIGHTS 18U

static double height(uint64_t k) { return 20 + 4 * (double)(k % HEIGHTS); }

static double wave(double t) {
    if (t < (double)from) return -40;
    uint64_t k = (uint64_t)((t - (double)from) / gap);
    if (count && k >= count) return -40;
    double d = t - (double)from - (double)k * gap, a = height(k) + 40;
    return d < 8 ? -40 + a * d / 8 : d < width ? a - 40 : d < width + 8 ? a - 40 - a * (d - width) / 8 : -40;
}

// When burst k crosses the level, 10 counts, in clocks
static double cross(uint64_t k) { return (double)from + (double)k * gap + 8 * 50 / (height(k) + 40); }

static int half_b;
static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double t = (double)clock;
    s->a_rise = s->a_fall = (uint8_t)(int8_t)lround(wave(t));
    s->b_rise = s->b_fall = (uint8_t)(sc.ch2.on ? (int8_t)lround(-wave(t)) : (int8_t)(lround(wave(t + 0.5)) + half_b));
}

static double gain(void) { return fpga_read(0x64) / 1024.0; }

static void boot(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    sc.ch1.range = 6, sc.ch1.uv = 1000000;
    sc.ch2.range = 3, sc.ch2.uv = 100000;
    from = 0, count = 0, gap = 9001.3, width = 600;
    scope_init();
    CHECK(scope_hw == &scope_hw_fh);
    scope_set_range_ch(1, 4);
    scope_set_range_ch(2, 4);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    fpga_write(0x02, 1);  // the MCU's layer clear: the traces below show
    for (unsigned k = 0; k < 19200; k++) fpga_write(0x01, 0);
    fpga_write(0x02, 0);
    fpga_write(0xC2, 0xF800);  // CH1
    gw_adc_source(adc, NULL);
    scope_set_segments(false);
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_display(2, false);
    scope_set_hoff(0);
    scope_set_trigger_uv(81000);  // 10 counts at 200 mV/div
    scope_set_timebase(7);        // 1 us/div
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    half_b = -(int8_t)(fpga_read(0x66) >> 8);
}

static void poll_us(uint32_t us) {
    uint64_t end = gw_time_ns() + (uint64_t)us * 1000U;
    while (gw_time_ns() < end) scope_poll();
}
static void poll_frames(uint32_t n) {
    uint32_t f = gw_panel_frames();
    while (gw_panel_frames() < f + n) scope_poll(), gw_run_clocks(500);  // stopped, a poll takes no time
}

static bool running(void) {
    struct scope_info si;
    scope_info(&si);
    return si.running;
}

static bool finish(uint32_t ms) {  // polls until stopped
    uint64_t end = gw_time_ns() + (uint64_t)ms * 1000000U;
    do scope_poll();
    while (running() && gw_time_ns() < end);
    return !running();
}

static struct scope_segs segs(void) {
    struct scope_segs s;
    scope_segs(&s);
    return s;
}

static unsigned index_of(unsigned n) {
    unsigned i = 0;
    while (scope_segments_value(i) != n) i++;
    return i;
}

// ---- what a record holds ----

static int8_t rec[16384];

// Which burst (its height's number), and that the trigger's value is where the level is crossed; -1: not a whole one
static int burst_of(int ch, const int8_t *v, unsigned n, const struct scope_window *w) {
    double g = ch == 2 ? -fpga_read(0x65) / 1024.0 : gain(), per = w->rate_hz / 125e6;
    int t = (int)floor(w->trig), step = w->peak ? 2 : 1;
    int at = t + (int)(width / 2 * per);
    if (t < 16 || at + 1 >= (int)n) return -1;
    double top = (g > 0 ? fmax(v[at], v[at + 1]) : fmin(v[at], v[at + 1])) / g;  // lane B reads up to 2 lower
    int k = (int)lround((top - 20) / 4);
    if (fabs(top - 20 - 4 * k) > 1.6 || k < 0 || k >= (int)HEIGHTS) return -1;
    if (per >= 0.9 && (v[t - 16] / g > -35 || v[t + 14] / g < top - 3)) return -1;
    for (int i = t + 12 * step; i < at; i++)
        if (abs(v[i] - v[at + ((i ^ at) & 1)]) > 1) return -1;  // two bursts' words in one record
    return k;
}

static int read_burst(int ch) {
    struct scope_window w;
    scope_window(&w);
    bool held = deep_hold(), ok = w.len <= sizeof rec;  // both pieces of one segment
    scope_window(&w);
    for (uint32_t i = 0; ok && i < w.len; i += DEEP_LEN) {
        unsigned n = w.len - i < DEEP_LEN ? w.len - i : DEEP_LEN;
        ok = deep_read_at(ch, rec + i, i, n) == (int)n;
    }
    deep_resume(held);
    if (!ok) return -2;
    return burst_of(ch, rec, w.len, &w);
}

// Every segment held: the bursts follow each other, at their times; returns the first one's number
static int check_all(unsigned held) {
    int first = -1;
    int64_t t64 = 0;
    for (unsigned i = 1; i <= held; i++) {
        CHECK(scope_segment_show(i, false) && segs().shown == i);
        int k = read_burst(1);
        if (i == 1) first = k;
        if (k != (int)((unsigned)(first + (int)i - 1) % HEIGHTS)) printf("segment %u holds burst %d, the first %d\n", i, k, first);
        CHECK(first >= 0 && k == (int)((unsigned)(first + (int)i - 1) % HEIGHTS));
        if (sc.ch2.on) CHECK(read_burst(2) >= 0);
        CHECK(scope_segment_time(i, &t64));
        double ns = (double)t64 / 64, want = 8 * (cross((uint64_t)first + i - 1) - cross((uint64_t)first));
        if (fabs(ns - want) > 1.5) printf("segment %u at %.2f ns, %.2f expected\n", i, ns, want);
        CHECK(fabs(ns - want) <= 1.5);
    }
    CHECK(!scope_segment_show(held + 1, false) && !scope_segment_show(0, false) && !scope_segment_time(held + 1, &t64));
    return first;
}

// Single: the first N bursts, at each number, in the order taken
static void single(void) {
    boot();
    for (unsigned i = 0; i < SCOPE_SEGS; i++) {
        unsigned n = scope_segments_value(i);
        scope_set_display(2, i & 1);
        CHECK(scope_set_segments_n(i) && scope_set_segments(true) && scope_segments_on());
        from = gw_clocks() + 9000;
        scope_set_sweep(SCOPE_SWEEP_SINGLE);
        CHECK((fpga_read(0x11) & 0x380) == 0x100 && !(fpga_read(0x1A) & 0x20));
        CHECK(finish(60));
        struct scope_segs s = segs();
        struct scope_window w;
        scope_window(&w);
        printf("Single, %u of %u, %u channels: %u values at %.4g MS/s\n", s.held, n, i & 1 ? 2 : 1, (unsigned)w.len,
               w.rate_hz / 1e6);
        CHECK(s.n == n && s.held == n && s.shown == n && s.total == n && !s.all);
        CHECK(w.len / w.rate_hz >= 15.9e-6);  // 16 divisions
        check_all(n);
    }
    CHECK(scope_set_segments(false) && segs().n == 200);  // still the stored record's
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    CHECK(finish(60) && segs().n == 0 && scope_depth_format() == 65536);
}

// Run: round many times, then the newest N at any Stop, in order
static void ring(void) {
    boot();
    CHECK(scope_set_segments(true));
    for (unsigned k = 0; k < 9; k++) {
        static const uint8_t ns[] = {2, 5, 10};
        unsigned n = ns[k % 3];
        scope_set_display(2, k / 3 == 1);
        scope_set_segments_n(index_of(n));
        from = gw_clocks() + 9000;
        scope_run(true);
        while (segs().total < 5 * n + k) scope_poll();
        struct scope_info si;
        scope_info(&si);
        CHECK(si.running && si.state == SCOPE_TRIG && segs().held == n && !segs().shown);
        gw_run_clocks((uint64_t)(test_rand() % 20000));
        scope_run(false);
        struct scope_segs s = segs();
        CHECK(!running() && s.held == n && s.shown == n && s.total >= 5 * n);
        int first = check_all(n);
        CHECK(first == (int)((s.total - n) % HEIGHTS));
    }
    // Fewer than N taken, and none
    scope_set_segments_n(index_of(100));
    from = gw_clocks() + 9000, count = 7;
    scope_run(true);
    poll_us(1500);
    scope_run(false);
    CHECK(segs().held == 7 && segs().total == 7 && check_all(7) == 0);
    count = 0, from = UINT64_MAX;
    scope_run(true);
    poll_us(500);
    CHECK(scope_busy_ms() == 0);
    scope_run(false);
    struct scope_info si;
    scope_info(&si);
    CHECK(!si.running && !si.stopping && !scope_has_record() && segs().held == 0 && !scope_segment_show(1, false));
}

// Read while they run: whole segments of one burst, both channels of one; or, once ten more have come and its place is
// written over, no data, and never a mix; the ring goes on
static void reads(void) {
    boot();
    scope_set_display(2, true);
    scope_set_segments_n(index_of(10));
    CHECK(scope_set_segments(true));
    from = gw_clocks() + 9000;
    scope_run(true);
    while (segs().held < 3) scope_poll();
    unsigned good = 0, late = 0;
    uint64_t longest = 0;
    uint32_t before = segs().total;
    for (unsigned k = 0; k < 40; k++) {
        poll_us((uint32_t)(test_rand() % 100));
        uint32_t count = segs().total;
        uint64_t t = gw_clocks();
        CHECK(deep_hold() && scope_has_record());
        int a = read_burst(1), b = read_burst(2);
        t = gw_clocks() - t;
        count = segs().total - count;
        if (t > longest) longest = t;
        deep_resume(true);
        good += a >= 0 && b == a;
        late += a >= 0 && b == -2;
        bool right = b == a ? count <= 10 : b == -2 && count >= 10;  // 10 fits both: it came about the last check
        if (a < 0 || !right) printf("read %u: bursts %d and %d, %u more meanwhile\n", k, a, b, (unsigned)count);
        CHECK(a >= 0 && right);
    }
    printf("%u of 40 reads whole, %u too late, %.2f bursts long at most; %u segments meanwhile\n", good, late,
           (double)longest / gap, (unsigned)(segs().total - before));
    // 4096 values at the bus's 20 clocks are 9.15 bursts, so 15 in 100 reads meet the tenth: how many is chance
    CHECK(good + late == 40 && good >= 20 && longest < 4096 * 22 && running() && segs().total > before + 40);
    // Two at the fastest triggers: what comes is whole, or nothing does
    scope_set_segments_n(index_of(2));
    gap = 2100.7;
    unsigned none = 0, wrong = 0;
    poll_us(500);
    for (unsigned k = 0; k < 20; k++) {
        poll_us(30);
        int a = read_burst(1);
        none += a == -2;
        wrong += a == -1;
    }
    printf("2 segments, a trigger every 17 us: %u of 20 reads without data, %u mixed\n", none, wrong);
    CHECK(wrong == 0 && running());
    int8_t pts[SCOPE_SCREEN_POINTS];
    struct scope_meas m;
    poll_frames(2);
    scope_measure(1, &m);
    CHECK(scope_read_screen(1, pts, SCOPE_SCREEN_POINTS) == (int)SCOPE_SCREEN_POINTS && m.max > 10 && m.min < -30);
    scope_run(false);
}

static unsigned rows_lit(int x, uint16_t colour, int *top) {
    const uint16_t *px = gw_panel_frame();
    unsigned n = 0;
    *top = 0;
    for (int y = 219; y >= 20; y--)
        if (px[y * 320 + x] == colour) n++, *top = y;
    return n;
}

// One after the other on the screen with its own numbers; all at once, the one chosen bright over the others
static void shown(void) {
    boot();
    scope_set_segments_n(index_of(10));
    CHECK(scope_set_segments(true));
    from = gw_clocks() + 9000;
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    CHECK(finish(60));
    double g = gain();
    int x = 160 + 40, top, dim;  // 1.6 us past the trigger: on the top
    for (unsigned i = 1; i <= 10; i++) {
        CHECK(scope_segment_show(i, false));
        struct scope_meas m;
        scope_measure(1, &m);  // of this one at once
        int want = (int)lround(height(i - 1) * g);
        CHECK(abs(m.max - want) <= 1);
        poll_frames(2);
        CHECK(rows_lit(x, 0xF800, &top) > 0 && abs(top - (118 - want)) <= 2 && rows_lit(x, 0x7800, &dim) == 0);
    }
    for (unsigned i = 1; i <= 10; i += 3) {
        uint64_t t0 = gw_time_ns();
        CHECK(scope_segment_show(i, true) && segs().all && segs().shown == i);
        double ms = (double)(gw_time_ns() - t0) / 1e6;
        poll_frames(3);
        int want = (int)lround(height(i - 1) * g), highest = (int)lround(height(9) * g);
        unsigned lit = rows_lit(x, 0xF800, &top), others = rows_lit(x, 0x7800, &dim);
        printf("all, segment %u: drawn in %.2f ms, bright at row %d (%d), dim up to %d (%d)\n", i, ms, top, 118 - want, dim,
               118 - highest);
        CHECK(lit && abs(top - (118 - want)) <= 2 && (i == 10 || (others && abs(dim - (118 - highest)) <= 2)));
        CHECK(read_burst(1) == (int)i - 1);
        struct scope_meas m;
        scope_measure(1, &m);
        CHECK(abs(m.max - highest) <= 1);  // over the picture's
    }
    scope_set_range_ch(1, 5);  // drawn again, all of them, at the new V/div
    poll_frames(3);
    CHECK(segs().all && rows_lit(x, 0xF800, &top) && rows_lit(x, 0x7800, &dim) && dim > top);  // the tenth is the highest
    CHECK(abs(top - (118 - (int)lround(height(9) * g * 0.4))) <= 2);
    CHECK(scope_segment_show(4, false) && !segs().all);
    scope_run(true);
    CHECK(!segs().all && !segs().shown && !scope_segment_show(1, false));
    scope_run(false);
}

// With the other modes, at slow timebases past DIV 255 and where Edge would roll
static void modes(void) {
    boot();
    scope_set_segments_n(index_of(50));
    for (unsigned k = 0; k < 6; k++) {
        static const struct { uint8_t acq, tb, two; } cases[] = {
            {SCOPE_ACQ_PEAK, 10, 0}, {SCOPE_ACQ_PEAK, 10, 1}, {SCOPE_ACQ_HRES, 10, 0}, {SCOPE_ACQ_HRES, 10, 1},
            {SCOPE_ACQ_SAMPLE, 16, 0}, {SCOPE_ACQ_SAMPLE, 16, 1}};
        unsigned tb = cases[k].tb;
        gap = tb == 16 ? 2300001.7 : 30011.3, width = tb == 16 ? 600000 : 6000;
        if (tb == 16) scope_set_segments_n(index_of(5));
        scope_set_display(2, cases[k].two);
        scope_set_timebase(tb);
        CHECK(scope_set_acq((enum scope_acq)cases[k].acq) && scope_set_segments(true));
        from = gw_clocks() + (tb == 16 ? 1200000 : 40000);
        scope_set_sweep(SCOPE_SWEEP_SINGLE);
        CHECK(finish(120));
        struct scope_window w;
        scope_window(&w);
        unsigned n = segs().held;
        printf("mode %u, timebase %u, %u channels: %u segments of %u values at %.4g MS/s, ACQ_DIV %u\n", cases[k].acq, tb,
               cases[k].two + 1U, n, (unsigned)w.len, w.rate_hz / 1e6, fpga_read(0x12));
        CHECK(n == segs().n && w.peak == (cases[k].acq == SCOPE_ACQ_PEAK));
        if (tb != 16) check_all(n);
        else for (unsigned i = 1; i <= n; i++) CHECK(scope_segment_show(i, false) && read_burst(1) == (int)i - 1);
    }
    // A slow timebase takes triggered records; averaging and segments replace each other
    from = UINT64_MAX;
    scope_set_acq(SCOPE_ACQ_SAMPLE);
    scope_set_timebase(22);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    CHECK(scope_segments_on() && !scope_hoff_rolling() && (fpga_read(0x11) & 0x140) == 0x100);
    CHECK(scope_set_segments(false) && scope_hoff_rolling() && (fpga_read(0x11) & 0x140) == 0x40);
    scope_set_timebase(7);
    CHECK(scope_set_segments(true) && scope_set_acq(SCOPE_ACQ_AVG) && !scope_segments_on() && (fpga_read(0x11) & 0x300) == 0x200);
    CHECK(scope_set_segments(true) && scope_acq() == SCOPE_ACQ_SAMPLE && (fpga_read(0x11) & 0x300) == 0x100);
    CHECK(!(fpga_read(0x1A) & 0x20));
}

static void older_image(void) {
    boot();
    CHECK(scope_set_segments(true));
    fpga_write(0x11, 0), fpga_write(0x23, 0);  // what the image loaded next starts with
    older = true;
    scope_restore();
    CHECK(!scope_can_segments() && !scope_segments_on() && !scope_set_segments(true) && !scope_set_segments_n(0));
    CHECK(segs().n == 0 && !scope_segment_show(1, false));
    poll_us(2000);
    older = false;
}

int main(int argc, char **argv) {
    static const struct {
        const char *name;
        void (*run)(void);
    } parts[] = {{"single", single}, {"ring", ring}, {"reads", reads}, {"shown", shown}, {"modes", modes},
                 {"older", older_image}};
    unsigned ran = 0;
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        bool want = argc < 2;
        for (int k = 1; k < argc; k++) want = want || !strcmp(argv[k], parts[i].name);
        if (!want) continue;
        ran++;
        parts[i].run();
        CHECK(gw_bus_errors() == 0);
        gw_close();
    }
    CHECK(ran == (argc < 2 ? sizeof parts / sizeof parts[0] : (unsigned)argc - 1U));
    printf("gw_seg: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
