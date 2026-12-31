// Host test of src/cal.c against tools/re/calformulas.py: its 48 fixed cases (this unit's stock
// values, SWD and emulation) and random cases it generated (cal_cases.h, tools/gen_cal_cases.py). Needs the record.
#include <stdio.h>
#include <string.h>

#include "cal.h"
#include "synth_record.h"

static int failures, checks;

#define CHECK(cond, ...)                         \
    do {                                         \
        checks++;                                \
        if (!(cond)) {                           \
            failures++;                          \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
        }                                        \
    } while (0)

static uint8_t rec[CAL_REC_LEN];

struct gen_case {
    const char *name;
    long amp, off;
    double hz;
    unsigned load;
    bool on;
    uint16_t r54, r5b, r56;
};
struct td_case {
    const char *name;
    double rate;
    uint32_t zip, interp;
    bool d8k;
    int hoff;
    int shift;
    uint16_t r24;
};
struct trig_case {
    const char *name;
    long level_mv, vdiv_mv;
    int pos;
    bool fall;
    uint16_t upper, lower;
};

// calformulas.py CHECKS_GEN, CHECKS_TD, CHECKS_TRIG (S = swd-boot.log, E = emulation)
static const struct gen_case gen_fixed[] = {
    {"S boot", 1000, 0, 100e3, 0, false, 0x0A8C, 0x29BE, 0x1B0B},
    {"E 2 V", 2000, 0, 1, 0, true, 0x0A8C, 0x5390, 0x1B0B},
    {"E 0.1 V", 100, 0, 1, 0, true, 0x2134, 0x1742, 0x1B0B},
    {"E +0.5 V", 100, 500, 1, 0, true, 0x2134, 0x1742, 0x17B7},
    {"E -0.5 V (stored -490)", 100, -490, 1, 0, true, 0x2134, 0x1742, 0x1E4E},
    {"E 1 V into 50", 1000, -240, 100e3, 50, false, 0x0A8C, 0x5390, 0x1B0B},
    {"E 12 MHz", 1000, -490, 12e6, 0, true, 0x0A8C, 0x2B73, 0x1E4E},
    {"E 27.5 MHz", 1000, -490, 27.5e6, 0, true, 0x0A8C, 0x318C, 0x1E4E},
    {"E 40 MHz", 1000, -490, 40e6, 0, true, 0x0A8C, 0x32F7, 0x1E4E},
    {"E 0.4 V 3 MHz", 400, -490, 3e6, 0, true, 0x2134, 0x5D4D, 0x1E4E},
    {"E 5 V 3 MHz", 5000, -490, 3e6, 0, true, 0x0A8C, 0xD1C8, 0x1E4E},
    {"E 6 V", 6000, -490, 3e6, 0, true, 0xFFFF, 0xFFFF, 0x1E4E},
    {"E 10 mV", 10, -490, 3e6, 0, true, 0x2134, 0x04B0, 0x1E4E},
    {"E 501 mV", 501, -490, 3e6, 0, true, 0x0A8C, 0x14F3, 0x1E4E},
    {"E off +2.5 V", 501, 2500, 3e6, 0, true, 0x0A8C, 0x14F3, 0x0A68},
    {"E off -3 V", 501, -3000, 3e6, 0, true, 0x0A8C, 0x14F3, 0x2F01},
};
static const struct td_case td_fixed[] = {
    {"E 5ns", 250, 1, 20, true, 0, -66, 0xFFFA},     {"E 10ns", 250, 1, 10, true, 0, -55, 0x0005},
    {"E 20ns", 250, 1, 5, true, 0, -76, 0},          {"E 50ns", 250, 1, 2, true, 0, -137, 0},
    {"E 100ns", 250, 1, 1, true, 0, -46, 0},         {"E 200ns", 250, 2, 1, true, 0, -49, 0},
    {"E 500ns", 250, 5, 1, true, 0, -64, 0},         {"E 1us", 250, 10, 1, true, 0, -93, 0},
    {"E 2us", 250, 20, 1, true, 0, -154, 0},         {"S+E 5us", 125, 25, 1, true, 0, -177, 0},
    {"E 10us", 62.5, 25, 1, true, 0, -177, 0},       {"S+E 20us", 25, 20, 1, true, 0, -147, 0},
    {"E 50us", 10, 25, 1, true, 0, -177, 0},         {"S+E 1ms", 0.5, 20, 1, true, 0, -147, 0},
    {"E 1ms 4K", 0.25, 10, 1, false, 0, -71, 0},     {"E 5ns hoff +1 div", 250, 1, 20, true, 25, -66, 0xFFE1},
    {"E 5ns hoff +0.4", 250, 1, 20, true, 10, -66, 0xFFF0}, {"E 5ns hoff -0.4", 250, 1, 20, true, -10, -66, 0x0004},
    {"E 5ns hoff -7", 250, 1, 20, true, -175, -66, 0xFFF5}, {"E 10ns hoff -87", 250, 1, 10, true, -87, -55, 0x000C},
    {"E 10ns hoff +5", 250, 1, 10, true, 5, -55, 0},
};
static const struct trig_case trig_fixed[] = {
    {"S+E 480 mV 1 V/div", 480, 1000, 0, false, 0x000C, 0x0000}, {"E 0 V", 0, 1000, 0, false, 0x0000, 0xFFF4},
    {"E 1 V", 1000, 1000, 0, false, 0x0019, 0x000D},   {"E -0.99 V", -990, 1000, 0, false, 0xFFE8, 0xFFDC},
    {"E falling 480 mV", 480, 1000, 0, true, 0x0018, 0x000C}, {"E 250 mV", 250, 1000, 0, false, 0x0006, 0xFFFA},
    {"E 270 mV", 270, 1000, 0, false, 0x0006, 0xFFFA}, {"E pos +1 div", 480, 1000, 25, false, 0x0025, 0x0019},
    {"E 500 mV/div", 480, 500, 25, false, 0x0031, 0x0025}, {"E 2 V/div", 480, 2000, 25, false, 0x001F, 0x0013},
    {"E 20 V clamped", 20000, 2000, 0, false, 0x0064, 0x0058},
};

#include "cal_cases.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

static void run_gen(const struct gen_case *c, unsigned n) {
    for (unsigned i = 0; i < n; i++, c++) {
        struct cal_gen g;
        cal_gen(rec, c->amp, c->off, c->hz, c->load, c->on, &g);
        CHECK(g.r54 == c->r54 && g.r5b == c->r5b && g.r56 == c->r56, "gen %s: %04X %04X %04X, want %04X %04X %04X",
              c->name, g.r54, g.r5b, g.r56, c->r54, c->r5b, c->r56);
    }
}

static void run_td(const struct td_case *c, unsigned n) {
    for (unsigned i = 0; i < n; i++, c++) {
        struct cal_tdelay t;
        bool ok = cal_tdelay(rec, c->rate, c->zip, c->interp, c->d8k, c->hoff, &t);
        CHECK(ok && t.shift == c->shift && t.r24 == c->r24, "tdelay %s: %d %04X, want %d %04X", c->name, t.shift,
              t.r24, c->shift, c->r24);
    }
}

static void run_trig(const struct trig_case *c, unsigned n) {
    for (unsigned i = 0; i < n; i++, c++) {
        int16_t u, l;
        cal_trig(c->level_mv * 1000LL, c->vdiv_mv, c->pos, c->fall, &u, &l);
        CHECK((uint16_t)u == c->upper && (uint16_t)l == c->lower, "trig %s: %04X %04X, want %04X %04X", c->name,
              (uint16_t)u, (uint16_t)l, c->upper, c->lower);
    }
}

// On a made-up record, so without the dump too. The word stock ignores (issue #15): no byte, no trim, and the rest of the
// calibration stands
static void half_trim(void) {
    static const struct { uint8_t set; int16_t word, trim; unsigned bad; } at[] = {
        {0x00, -2289, 0, 0}, {0xFF, -1, 0, 0}, {0x00, 24, 0, 0}, {0x55, -15, -15, 0}, {0x55, 64, 64, 0}, {0x55, -2289, -2289, CAL_BAD_FRONT},
    };
    uint8_t r[CAL_REC_LEN];
    synth_record(r, sizeof r);
    for (unsigned i = 0; i < N(at); i++) {
        r[0x1E6] = at[i].set;
        synth_put16(r, 0x668, (uint16_t)at[i].word);
        CHECK(cal_half_trim(r) == at[i].trim && cal_check(r) == at[i].bad, "half trim %u: %d, %X", i, cal_half_trim(r), cal_check(r));
    }
}

int main(int argc, char **argv) {
    half_trim();
    if (failures) return 1;
    checks = 0;  // the rest counts its own
    const char *path = argc > 1 ? argv[1] : FLASH_DUMP;
    FILE *f = fopen(path, "rb");
    if (!f || fseek(f, 0x7D800, SEEK_SET) || fread(rec, 1, sizeof rec, f) != sizeof rec) {
        printf("SKIP: no calibration record in %s\n", path);
        return 77;
    }
    fclose(f);
    CHECK(cal_check(rec) == 0, "cal_check %X, want 0", cal_check(rec));
    run_gen(gen_fixed, N(gen_fixed));
    CHECK(cal_gen_floor_mv(rec) == 20, "generator floor %ld mV, want 20 (gen.c scales below it)", cal_gen_floor_mv(rec));
    run_td(td_fixed, N(td_fixed));
    run_trig(trig_fixed, N(trig_fixed));
    int fixed = checks - 1;
    run_gen(gen_random, N(gen_random));
    run_td(td_random, N(td_random));
    run_trig(trig_random, N(trig_random));

    // Stock's loop levels (08045528): every case is stock's own output in fpgaemu.py with these 62/63/E8 answers
    static const struct { int16_t max, min, up, lo; } per[] = {
        {0, 0, 4, -4}, {12, -13, 4, -4}, {100, 40, 74, 66}, {-20, -31, -21, -29}, {13, -14, 4, -4},
    };
    for (unsigned i = 0; i < N(per); i++) {
        int16_t u, l;
        cal_period_levels(per[i].max, per[i].min, &u, &l);
        CHECK(u == per[i].up && l == per[i].lo, "period levels %d %d: %d %d, want %d %d", per[i].max, per[i].min, u,
              l, per[i].up, per[i].lo);
    }
    static const uint16_t edge[][2] = {{0, 0}, {0xF30C, 0xF50A}, {0x0A05, 0x0A05}, {0xECFB, 0xEDFA}, {0x807F, 0x9966}};
    for (unsigned i = 0; i < N(edge); i++) {
        uint16_t v = cal_edge_levels(edge[i][0]);
        CHECK(v == edge[i][1], "edge levels %04X: %04X, want %04X", edge[i][0], v, edge[i][1]);
    }
    int levels = (int)(N(per) + N(edge));

    uint8_t bad[CAL_REC_LEN];  // implausible records must be caught
    memcpy(bad, rec, sizeof bad);
    bad[0x3C] = 0xFF;
    CHECK(cal_check(bad) == 0xF, "no model string: %X", cal_check(bad));
    memcpy(bad, rec, sizeof bad);
    bad[0x46A] = 0;
    CHECK(cal_check(bad) == CAL_BAD_GEN, "no generator ranges: %X", cal_check(bad));
    memcpy(bad, rec, sizeof bad);
    bad[0x2BA + 0x91] = 0x7F;  // row 1 entry 0 coarse high byte: 32k
    CHECK(cal_check(bad) == CAL_BAD_TDELAY, "trigger-delay entry out of range: %X", cal_check(bad));
    memcpy(bad, rec, sizeof bad);
    memset(bad + 0x282, 0xFF, 2);
    CHECK(cal_check(bad) == CAL_BAD_FRONT, "erased trim: %X", cal_check(bad));

    printf("%d checks (%d fixed cases, %d random, %d loop levels, 5 plausibility), %d failed\n", checks, fixed,
           checks - fixed - levels - 5, levels, failures);
    return failures ? 1 : 0;
}
