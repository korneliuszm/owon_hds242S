// Host test of src/timebase.c against stock's register writes per timebase
// (out/firmware/sweep-timebase.txt, emulated, CH1 only, 8K), its names and rate strings, and the menu's list;
// and the horizontal position (running 15/17, limits, stopped pan) against hpos_cases.h (emulated too).
#include <stdio.h>
#include <string.h>

#include "cal.h"
#include "oscfmt.h"
#include "stock_fmt.h"
#include "timebase.h"
#include "ui/menu_scope.h"

struct hpos_run {
    uint8_t tb, nch;
    int32_t req, h;
    uint32_t pre, post;
    uint16_t r24, r22;
};
struct hpos_lim {
    uint8_t tb, nch;
    int32_t lo, hi;
};
struct hpos_stop {
    uint8_t tb;
    int32_t hrun, req, h, r1c;
    uint16_t r60, r61, r24;
    uint8_t r11;
};
#include "hpos_cases.h"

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

static const struct {
    const char *name, *rate;  // header SCALE, SAMPLERATE
    uint32_t div;             // 12/13
    uint16_t mul;             // 14
    uint32_t start, step, count;  // 1C, 1E, 20
    uint16_t interp;          // 25
    int r22;
    uint16_t r24;
    bool roll;  // 26
} want[TIMEBASE_COUNT] = {
    {"5.0ns", "250MSa/s", 1, 2, 0xF97, 1, 300, 20, -66, 0xFFFA, false},
    {"10ns", "250MSa/s", 1, 2, 0xF90, 1, 300, 10, -55, 0x0005, false},
    {"20ns", "250MSa/s", 1, 2, 0xF81, 1, 300, 5, -76, 0, false},
    {"50ns", "250MSa/s", 1, 2, 0xF54, 1, 300, 2, -137, 0, false},
    {"100ns", "250MSa/s", 1, 2, 0xF09, 1, 300, 1, -46, 0, false},
    {"200ns", "250MSa/s", 1, 2, 0xE73, 2, 600, 1, -49, 0, false},
    {"500ns", "250MSa/s", 1, 2, 0xCB1, 5, 600, 1, -64, 0, false},
    {"1.0us", "250MSa/s", 1, 2, 0x9C3, 10, 600, 1, -93, 0, false},
    {"2.0us", "250MSa/s", 1, 2, 0x3E7, 20, 600, 1, -154, 0, false},
    {"5.0us", "125MSa/s", 1, 1, 0x0F9, 25, 600, 1, -177, 0, false},
    {"10us", "62.5MSa/s", 2, 1, 0x0F9, 25, 600, 1, -177, 0, false},
    {"20us", "25MSa/s", 5, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"50us", "12.5MSa/s", 10, 1, 0x0F9, 25, 600, 1, -177, 0, false},
    {"100us", "5MSa/s", 25, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"200us", "2.5MSa/s", 50, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"500us", "1MSa/s", 125, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"1.0ms", "500KSa/s", 250, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"2.0ms", "250KSa/s", 500, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"5.0ms", "100KSa/s", 1250, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"10ms", "50KSa/s", 2500, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"20ms", "25KSa/s", 5000, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"50ms", "10KSa/s", 12500, 1, 0x3E7, 20, 600, 1, -147, 0, false},
    {"100ms", "5KSa/s", 25000, 1, 0x7CF, 20, 600, 1, -147, 0, true},
    {"200ms", "2.5KSa/s", 50000, 1, 0x7CF, 20, 600, 1, -147, 0, true},
    {"500ms", "1KSa/s", 0x1E847, 1, 0x7CF, 20, 600, 1, -147, 0, true},
    {"1.0s", "500Sa/s", 0x3D08F, 1, 0x7CF, 20, 600, 1, -147, 0, true},
    {"2.0s", "250Sa/s", 0x7A11F, 1, 0x7CF, 20, 600, 1, -147, 0, true},
    {"5.0s", "100Sa/s", 0x1312D0, 1, 0x7CF, 20, 600, 1, -147, 0, true},
    {"10s", "50Sa/s", 0x2625A0, 1, 0x7CF, 20, 600, 1, -147, 0, true},
};

static char outbuf[64];
static const char *rate_str(double r) {
    scpi_out_t o = {.buf = outbuf, .cap = sizeof outbuf - 1};
    stock_rate(&o, r);
    outbuf[o.len] = 0;
    return outbuf;
}

// Stock's name in the menu's style: no ".0", micro sign for u
static void menu_style(const char *s, char *d, size_t n) {
    size_t o = 0;
    for (; *s && o + 3 < n; s++) {
        if (s[0] == '.' && s[1] == '0') {
            s++;
        } else if (*s == 'u') {
            for (const char *m = UI_MICRO; *m; m++) d[o++] = *m;
        } else {
            d[o++] = *s;
        }
    }
    d[o] = 0;
}

static void test_table(void) {
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        struct timebase_acq a;
        timebase_acq(i, true, &a);
        const char *n = want[i].name;
        CHECK(!strcmp(timebase_name(i), n), "%u name %s", i, timebase_name(i));
        CHECK(a.div == want[i].div, "%s 12 %u", n, a.div);
        CHECK(a.mul == want[i].mul, "%s 14 %u", n, a.mul);
        CHECK(a.start == want[i].start, "%s 1C %X", n, a.start);
        CHECK(a.step == want[i].step, "%s 1E %u", n, a.step);
        CHECK(a.count == want[i].count, "%s 20 %u", n, a.count);
        CHECK(a.interp == want[i].interp, "%s 25 %u", n, a.interp);
        CHECK(a.roll == want[i].roll, "%s 26 %d", n, a.roll);
        CHECK(a.pre == (a.mul == 2 ? 0xFBEU : 0xFBFU) && a.post == (a.mul == 2 ? 0xFC2U : 0xFC1U), "%s 15/17", n);
        CHECK(!strcmp(rate_str(timebase_rate(i, true)), want[i].rate), "%s rate %s", n, outbuf);
        int32_t r22;
        uint16_t r24;
        timebase_fallback_shift(i, &r22, &r24);
        CHECK(r22 == want[i].r22 && r24 == want[i].r24, "%s fallback %d %04X", n, (int)r22, r24);
        CHECK(timebase_find(timebase_seconds(i)) == (int)i, "%s find", n);
    }
    CHECK(!strcmp(timebase_name(TIMEBASE_BOOT), "1.0ms"), "boot");
    CHECK(timebase_find(3e-3) == -1 && timebase_find(0) == -1 && timebase_find(2e3) == -1 && timebase_find(20) == -1, "no such step");
    CHECK(timebase_find(2e-5) == 11 && timebase_find(10) == 28 && timebase_find(5e-9) == 0, "find");
}

// Two channels: no 250 MS/s; the window follows from 125 MS/s (stock at 1 us: 14 = 1, 1E = 5, 1C = CB1)
static void test_two_channels(void) {
    struct timebase_acq a;
    timebase_acq(7, false, &a);
    CHECK(a.mul == 1 && a.step == 5 && a.start == 0xCB1 && a.count == 600 && a.pre == 0xFBF, "1us two");
    CHECK(!strcmp(rate_str(timebase_rate(7, false)), "125MSa/s"), "1us two rate %s", outbuf);
    timebase_acq(6, false, &a);  // 2.5 samples a column: stock writes 1E = 3 (emulated, 2026-11-30)
    CHECK(a.step == 3 && a.start == 3624 && a.count == 600, "500ns two: 1E %u 1C %u", a.step, a.start);
    timebase_acq(0, false, &a);
    CHECK(a.mul == 1 && a.step == 1 && a.interp == 40 && a.count == 300, "5ns two: interp %u", a.interp);
    timebase_acq(16, false, &a);
    CHECK(a.mul == 1 && a.div == 250 && a.start == 0x3E7, "1ms two");
}

static void test_rate_strings(void) {
    CHECK(!strcmp(rate_str(0.025), "0.025Sa/s"), "%s", outbuf);
    CHECK(!strcmp(rate_str(1.25e3), "1.25KSa/s"), "%s", outbuf);
    CHECK(!strcmp(rate_str(1e9), "1GSa/s"), "%s", outbuf);
    CHECK(!strcmp(rate_str(999), "999Sa/s"), "%s", outbuf);
}

static void test_menu(void) {
    unsigned n = 0;
    while (ui_timebase_names[n]) n++;
    CHECK(n == TIMEBASE_COUNT, "menu has %u timebases", n);
    for (unsigned i = 0; i < n && i < TIMEBASE_COUNT; i++) {
        char s[16];
        menu_style(timebase_name(i), s, sizeof s);
        CHECK(!strcmp(s, ui_timebase_names[i]), "menu %u: %s, want %s", i, ui_timebase_names[i], s);
    }
}

// Fine timebases: 3 digits and whole ns, the list's own values as their indexes, names, the grid's steps, limits
static void test_fine(void) {
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        CHECK(timebase_of_ns(timebase_ns(i)) == i && timebase_valid(i) && !timebase_is_fine(i), "list %u", i);
        CHECK(timebase_nearest(i) == i, "nearest of list %u", i);
    }
    static const struct {
        uint64_t in, ns;
        const char *name;
    } cases[] = {
        {3470, 3470, "3.47us"},  {3474, 3470, "3.47us"}, {3475, 3480, "3.48us"}, {6, 6, "6.0ns"},
        {55, 55, "55ns"},        {347, 347, "347ns"},    {1100000, 1100000, "1.1ms"}, {1050000, 1050000, "1.05ms"},
        {99950, 100000, "100us"},  {9995, 10000, "10us"}, {3000000000ULL, 3000000000ULL, "3.0s"},
        {1, 5, "5.0ns"},         {99999999999ULL, 10000000000ULL, "10s"}, {7340000000ULL, 7340000000ULL, "7.34s"},
    };
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        unsigned t = timebase_of_ns(cases[k].in);
        CHECK(timebase_valid(t) && timebase_ns(t) == cases[k].ns && !strcmp(timebase_name(t), cases[k].name),
              "%llu ns: %llu, %s", (unsigned long long)cases[k].in, (unsigned long long)timebase_ns(t), timebase_name(t));
    }
    CHECK(!timebase_valid(TIMEBASE_FINE | 50U) && !timebase_valid(TIMEBASE_FINE | 11U << 10 | 100U) &&
              !timebase_valid(TIMEBASE_FINE | 200U) && timebase_ns(TIMEBASE_FINE | 50U) == 0,
          "invalid fine ones");  // m below 100; e past 10; 2 ns below the limit
    // Nearest by ratio: 3.47 us is 1.44 from 5 us and 1.74 from 2 us; 3.16 us (under the mean 3.162) is 2 us's
    CHECK(timebase_nearest(timebase_of_ns(3470)) == 9 && timebase_nearest(timebase_of_ns(3160)) == 8, "nearest");
    // The grid: 1.0, 1.1 ... 9.9 of each decade, and whole ns below 100
    static const uint64_t up[][2] = {{3470, 3500}, {990, 1000}, {1000, 1100}, {99, 100}, {9, 10}, {5, 6},
                                     {9900000000ULL, 10000000000ULL}, {10000000000ULL, 10000000000ULL}};
    for (unsigned k = 0; k < sizeof up / sizeof up[0]; k++) {
        uint64_t got = timebase_ns(timebase_fine_step(timebase_of_ns(up[k][0]), true));
        CHECK(got == up[k][1], "up from %llu: %llu", (unsigned long long)up[k][0], (unsigned long long)got);
    }
    static const uint64_t down[][2] = {{3470, 3400}, {3400, 3300}, {1000, 990}, {100, 99}, {10, 9}, {6, 5}, {5, 5}};
    for (unsigned k = 0; k < sizeof down / sizeof down[0]; k++) {
        uint64_t got = timebase_ns(timebase_fine_step(timebase_of_ns(down[k][0]), false));
        CHECK(got == down[k][1], "down from %llu: %llu", (unsigned long long)down[k][0], (unsigned long long)got);
    }
    // A fine one's window: its divider spans 16 divisions or more; rolls by time, as the list's
    struct timebase_acq a;
    timebase_acq(timebase_of_ns(1300000), true, &a);
    CHECK(a.div == 325 && a.mul == 1 && !a.roll, "1.3 ms: div %u mul %u", (unsigned)a.div, a.mul);
    timebase_acq(timebase_of_ns(3470), true, &a);
    CHECK(a.div == 1 && a.mul == 1, "3.47 us: div %u mul %u", (unsigned)a.div, a.mul);
    timebase_acq(timebase_of_ns(1500), true, &a);
    CHECK(a.div == 1 && a.mul == 2, "1.5 us: 250 MS/s");
    CHECK(timebase_roll(timebase_of_ns(110000000)) && !timebase_roll(timebase_of_ns(99000000)), "roll from 100 ms");
    CHECK(timebase_forced_roll(timebase_of_ns(21000000)) && !timebase_forced_roll(timebase_of_ns(19000000)), "forced roll");
}

// The trigger delay cal.c computes from this unit's record for each window equals stock's (needs the dump)
static void test_tdelay(const char *path) {
    static uint8_t rec[CAL_REC_LEN];
    FILE *f = fopen(path, "rb");
    if (!f || fseek(f, 0x7D800, SEEK_SET) || fread(rec, 1, sizeof rec, f) != sizeof rec) {
        printf("no record at %s: trigger-delay check skipped\n", path);
        if (f) fclose(f);
        return;
    }
    fclose(f);
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        struct timebase_acq a;
        struct cal_tdelay d;
        timebase_acq(i, true, &a);
        bool ok = cal_tdelay(rec, a.rate_msps, a.step, a.interp, true, 0, &d);
        CHECK(ok && d.shift == want[i].r22 && d.r24 == want[i].r24, "%s cal 22 %d 24 %04X", want[i].name,
              (int)d.shift, d.r24);
    }
}

static int32_t clamp32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

// h = 0 is what timebase_acq() says; the rest is stock's emulated writes. REC is the unit's record or NULL.
static void test_hpos(const uint8_t *rec) {
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        for (int one = 0; one < 2; one++) {
            struct timebase_acq a;
            uint32_t pre, post;
            timebase_acq(i, one, &a);
            timebase_trigger(i, one, TIMEBASE_DEPTH, 0, &pre, &post);
            CHECK(pre == a.pre && post == a.post, "%s one=%d h=0: %u/%u, acq %u/%u", want[i].name, one, pre, post,
                  a.pre, a.post);
        }
    }
    unsigned ok = 0, tdelay = 0;
    for (unsigned k = 0; k < sizeof hpos_run / sizeof hpos_run[0]; k++) {
        const struct hpos_run *c = &hpos_run[k];
        unsigned depth = TIMEBASE_DEPTH;
        bool one = c->nch == 1;
        int32_t lo, hi, pre_ok = 1;
        uint32_t pre, post;
        timebase_hlimits(c->tb, one, depth, &lo, &hi);
        int32_t h = clamp32(c->req, lo, hi);
        timebase_trigger(c->tb, one, depth, c->h, &pre, &post);
        if (h != c->h || pre != c->pre || post != c->post) {
            pre_ok = 0;
            CHECK(0, "%s ch%d req %d: h %d (stock %d, limits %d..%d) pre/post %u/%u, stock %u/%u", want[c->tb].name,
                  c->nch, c->req, h, c->h, lo, hi, pre, post, c->pre, c->post);
        }
        ok += (unsigned)pre_ok;
        checks++;
        if (rec && !(c->tb == 6 && !one)) {  // not 500 ns with two channels: stock's 22 there uses 2.5 samples a column
            struct timebase_acq a;
            struct cal_tdelay d;
            timebase_acq(c->tb, one, &a);
            bool good = cal_tdelay(rec, a.rate_msps, a.step, a.interp, true, c->h, &d);
            CHECK(good && (uint16_t)d.shift == c->r22 && d.r24 == c->r24, "%s ch%d h %d: 22 %04X 24 %04X, stock %04X %04X",
                  want[c->tb].name, c->nch, c->h, (uint16_t)d.shift, d.r24, c->r22, c->r24);
            tdelay++;
        }
    }
    for (unsigned k = 0; k < sizeof hpos_lim / sizeof hpos_lim[0]; k++) {
        const struct hpos_lim *c = &hpos_lim[k];
        int32_t lo, hi;
        timebase_hlimits(c->tb, c->nch == 1, TIMEBASE_DEPTH, &lo, &hi);
        CHECK((!c->lo || lo == c->lo) && (!c->hi || hi == c->hi), "%s ch%d limits %d..%d, stock %d..%d (0: not reached)", want[c->tb].name, c->nch, lo, hi, c->lo,
              c->hi);
    }
    unsigned pans = 0;
    for (unsigned k = 0; k < sizeof hpos_stop / sizeof hpos_stop[0]; k++) {
        const struct hpos_stop *c = &hpos_stop[k];
        struct timebase_pan p;
        timebase_pan(c->tb, true, TIMEBASE_DEPTH, c->hrun, c->hrun, &p);
        int32_t h = clamp32(c->req, p.lo, p.hi);
        timebase_pan(c->tb, true, TIMEBASE_DEPTH, c->hrun, h, &p);
        CHECK(h == c->h && p.start == c->r1c && p.first == c->r60 && p.last == c->r61 && c->r11 == 1,
              "%s stopped at h %d, req %d: h %d (stock %d) 1C %d (%d) 60/61 %u/%u (%u/%u)", want[c->tb].name, c->hrun, c->req, h,
              c->h, p.start, c->r1c, p.first, p.last, c->r60, c->r61);
        pans++;
        if (rec) {  // 24 stays the calibration value where a column is a whole sample or more
            struct timebase_acq a;
            struct cal_tdelay d;
            timebase_acq(c->tb, true, &a);
            CHECK(cal_tdelay(rec, a.rate_msps, a.step, a.interp, true, 0, &d) && d.r24 == c->r24,
                  "%s stopped: 24 %04X, stock %04X", want[c->tb].name, d.r24, c->r24);
        }
    }
    printf("horizontal position: %u of %zu running cases, %u of %zu stopped pans checked%s\n", ok,
           sizeof hpos_run / sizeof hpos_run[0], pans, sizeof hpos_stop / sizeof hpos_stop[0],
           rec ? "" : " (22/24 skipped: no record)");
    (void)tdelay;
}

int main(int argc, char **argv) {
    test_table();
    test_two_channels();
    test_rate_strings();
    test_menu();
    test_fine();
    const char *path = argc > 1 ? argv[1] : FLASH_DUMP;
    test_tdelay(path);
    static uint8_t rec[CAL_REC_LEN];
    FILE *f = fopen(path, "rb");
    bool have = f && !fseek(f, 0x7D800, SEEK_SET) && fread(rec, 1, sizeof rec, f) == sizeof rec;
    if (f) fclose(f);
    test_hpos(have ? rec : NULL);
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
