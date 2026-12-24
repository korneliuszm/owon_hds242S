// gen.c's tables on our gateware's Verilated core, on the quick model: every shape fills all 8192 entries, so none plays
// an entry the last table left; the triangle after a pulse (last entry 0) moves at most a step per DAC sample.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen.h"
#include "genuser.h"
#include "genwave.h"
#include "gw_model.h"
#include "scope.h"
#include "scope_hw.h"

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

static unsigned entries;  // GEN_TABLE writes since the last GEN_TABLE_RST
uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (index == 0x83) entries = 0;
    if (index == 0x84) entries++;
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static void w16(unsigned at, int v) { rec_image[at] = (uint8_t)v, rec_image[at + 1] = (uint8_t)(v >> 8); }
static void w32(unsigned at, int v) { w16(at, v), w16(at + 2, v >> 16); }

static void boot(void) {
    memcpy(rec_image, "HDS25S", 6);  // a generator's calibration, as test_gw_trgout's
    memcpy(rec_image + 0x3C, "HDS2-25-2S_1", 12);
    rec_image[0x7E] = 1;
    w16(0x46A, 1), w16(0x46C, 0x0A8C);
    w16(0x476, 100), w16(0x478, 500), w16(0x47A, 5000), w16(0x47C, 25000);
    w32(0x4A0, -2500), w32(0x4A4, 20000 + 12500), w32(0x4A8, 2500), w32(0x4AC, 20000 - 12500);
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    scope_init();
    gen_set_group(scope_gen_group());
    gen_init();
}

static void full(const char *what, bool loaded) {
    if (!loaded || entries != 8192) printf("%s: %u table entries written\n", what, entries);
    CHECK(loaded && entries == 8192);
}

static void upload(unsigned n) {  // a host table of n points, 0 to 4095
    static uint8_t b[2048];
    for (unsigned i = 0; i < n; i++) b[2 * i] = (uint8_t)(i * 4095 / (n - 1)), b[2 * i + 1] = (uint8_t)(i * 4095 / (n - 1) >> 8);
    static const int owner = 1;
    CHECK(genuser_begin(&owner, 2 * n) == 0);
    genuser_data(&owner, b, 2 * n);
    CHECK(genuser_end(&owner) == 0);
    gen_user_loaded();
}

static void tables(void) {
    boot();
    CHECK(gen_set_freq(1000));
    full("sine", gen_load(GEN_SINE, false));
    full("square, its engine", gen_load(GEN_SQUARE, false));
    full("pulse", gen_load(GEN_PULSE, false));
    static const int syms[] = {0, 1, 50, 80, 99, 100};
    for (unsigned i = 0; i < sizeof syms / sizeof syms[0]; i++) {
        CHECK(gen_set_symmetry(syms[i]));
        char what[32];
        snprintf(what, sizeof what, "ramp at %d %%", syms[i]);
        full(what, gen_load(GEN_RAMP, false));
    }
    full("triangle", gen_load(GEN_TRI, false));
    for (int w = 0; w < GENWAVE_COUNT; w++) {
        CHECK(gen_set_arb(w));
        full(genwave_names[w], gen_load(GEN_ARB, false));
    }
    upload(1000);
    CHECK(gen_user());
    full("user table", gen_load(GEN_ARB, false));
    CHECK(gen_set_freq(10e3));
    full("square, the pulse table", gen_load(GEN_SQUARE, false));
}

// The bench's fault (2026-12-20): stock's 8191-point ramp left the pulse's last 0, the triangle's top dropped to its bottom
static void triangle(void) {
    boot();
    CHECK(gen_set_freq(10e3) && gen_set_amplitude(2000));  // 0.66 entries a clock: every entry played
    CHECK(gen_load(GEN_PULSE, true));
    gw_run_clocks(20000);
    CHECK(gen_load(GEN_TRI, true));
    gw_run_clocks(2000);
    unsigned amp = fpga_read(0x5B), lim = (5U * amp >> 16) + 1U;  // the table's steps are 3 to 5
    int last = -1, jump = 0, lo = 0x3FFF, hi = 0;
    for (unsigned k = 0; k < 30000; k++) {  // 2.4 periods
        gw_run_clocks(1);
        struct gw_pins p;
        gw_get_pins(&p);
        int v = p.dac & 0x3FFF;
        if (last >= 0 && abs(v - last) > jump) jump = abs(v - last);
        lo = v < lo ? v : lo, hi = v > hi ? v : hi, last = v;
    }
    printf("triangle: DAC %d to %d, largest step %d (allowed %u)\n", lo, hi, jump, lim);
    CHECK(gen_is_on() && hi - lo > (int)(0x3FFF * amp >> 16) - 8 && jump <= (int)lim);
    gen_output(false);
}

// Clocks until the DAC is past its middle (HIGH) or not, at most MOST
static unsigned until(bool high, unsigned most) {
    unsigned n = 0;
    for (; n < most; n++) {
        struct gw_pins p;
        gw_get_pins(&p);
        if (((p.dac & 0x3FFF) > 0x2000) == high) break;
        gw_run_clocks(1);
    }
    return n;
}

// The timed pulse: high first, both times to the clock, and a long low one shortened isn't waited out
static void timed(void) {
    boot();
    CHECK(gen_set_amplitude(2000));
    CHECK(gen_set_time(true, (struct gentime){20000, GENTIME_US}) && gen_set_time(false, (struct gentime){2000, GENTIME_S}));
    full("timed pulse", gen_load(GEN_TIMED, false));
    gen_output(true);
    unsigned first = until(true, 1000), high = until(false, 5000);
    printf("timed: high after %u clocks, for %u\n", first, high);
    CHECK(first < 200 && high >= 2490 && high <= 2505);  // the first also shows until the next level's edge only
    gw_run_clocks(20000);
    CHECK(until(true, 50000) == 50000);  // 2 s of low
    CHECK(gen_set_time(false, (struct gentime){1, GENTIME_MS}));  // to 1 us
    CHECK(until(true, 2000) < 200);
    until(false, 5000);
    for (int k = 0; k < 3; k++) {
        unsigned l = until(true, 5000), h = until(false, 5000);
        printf("timed: low %u, high %u clocks\n", l, h);
        CHECK(l == 125 && h == 2500);
    }
    CHECK(gen_set_time(true, (struct gentime){1500, GENTIME_US}) && gen_set_time(false, (struct gentime){40, GENTIME_MS}));
    until(true, 6000), until(false, 6000), until(true, 6000), until(false, 6000);
    unsigned l = until(true, 9000), h = until(false, 9000);
    printf("timed: low %u, high %u clocks\n", l, h);
    CHECK(l == 5000 && h == 188);  // 1.5 us: 187.5 clocks
    // Two seconds of low again, then the square: none of it is left
    CHECK(gen_set_time(false, (struct gentime){2000, GENTIME_S}));
    gw_run_clocks(10000);
    CHECK(gen_set_freq(9000) && gen_load(GEN_SQUARE, true));
    until(true, 20000), until(false, 20000);
    CHECK(until(true, 20000) == 6944 && until(false, 20000) == 6944);
    gen_output(false);
}

int main(int argc, char **argv) {
    static const struct {
        const char *name;
        void (*run)(void);
    } parts[] = {{"tables", tables}, {"triangle", triangle}, {"timed", timed}};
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
    printf("gw_gen: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
