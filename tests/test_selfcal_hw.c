// selfcal_hw.c, selfcal.c, scope.c, deepread.c and gen.c together on a fake FPGA that answers a deep read from the
// registers (position DAC 50/51, gain trim 5A, the generator's output and amplitude) with this unit's calibration
// record from the flash dump (skipped without it): the two steps through the real scope and generator calls, and
// above all that every setting, the generator's and the trims come back after a run, a refusal and a cancel.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen.h"
#include "scope.h"
#include "selfcal.h"
#include "selfcal_hw.h"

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

uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }
bool res_replying(void) { return false; }

static uint16_t rec16(unsigned off) { return (uint16_t)(rec_image[off] | rec_image[off + 1] << 8); }

// The unit as the model has it: offsets in counts at 0 V, the DAC's true size, the gain error of half B per range
static struct {
    double off[2][10], dpc[2][10], gdiff0[10], gstep[10];
    double sig_pp;  // a signal on CH2 in the zero step
    bool no_cable;
    unsigned long long rng;
} U;
static double uni(void) {
    U.rng ^= U.rng << 13;
    U.rng ^= U.rng >> 7;
    U.rng ^= U.rng << 17;
    return (double)(U.rng >> 11) / 9007199254740992.0;
}
static double gauss(void) { return sqrt(-2 * log(uni() + 1e-300)) * cos(6.283185307179586 * uni()); }
static int sat(double v) { return v > 127 ? 127 : v < -127 ? -127 : (int)floor(v + 0.5); }

static int8_t rec[SELFCAL_N];
static int rd_ch, rd_n;

static void make_record(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    int r = c.range;
    if (regs[0x90]) {  // the generator's sine on CH1, through the two halves of the 250 MS/s mode
        double mv = (double)scope_range_mv(r);
        double amp = U.no_cable ? 0 : (double)gen_amplitude_mv() / 2 / (mv / 25);
        double gb = U.gdiff0[r] - U.gstep[r] * (regs[0x5A] - (regs[0x59] + (int16_t)rec16(0x668)));
        int par = uni() < 0.5;
        double ph = 6.283185307179586 * uni();
        for (unsigned n = 0; n < SELFCAL_N; n++) {
            bool b = ((n + (unsigned)par) & 1U) != 0;
            double v = amp * sin(6.283185307179586 * n / SELFCAL_N + ph) * (b ? 1 + gb : 1.0);
            rec[n] = (int8_t)sat(v + 0.8 * gauss());
        }
        return;
    }
    // 0 V: the unit's offset moved by the position DAC's difference from stock's value at position 0
    unsigned a = ch == 1 ? 0x202 : 0x222, bb = ch == 1 ? 0x242 : 0x262;
    int32_t base = rec16(a + 2U * (unsigned)r) + (75 * ((int32_t)rec16(bb + 2U * (unsigned)r) - (int32_t)rec16(a + 2U * (unsigned)r))) / 150;
    double dac = regs[ch == 1 ? 0x50 : 0x51];
    double level = U.off[ch - 1][r] - (dac - base) / U.dpc[ch - 1][r];
    double ph = 6.283185307179586 * uni();
    for (unsigned n = 0; n < SELFCAL_N; n++) {
        double sig = ch == 2 ? U.sig_pp / 2 * sin(6.283185307179586 * 11 * n / SELFCAL_N + ph) : 0;
        rec[n] = (int8_t)sat(level + sig + 0.8 * gauss());
    }
}

static volatile uint16_t table_port;
volatile uint16_t *fpga_reg(uint8_t index) {
    (void)index;
    return &table_port;
}

void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    if (index == 0x3A) rd_ch = 0;
}

uint16_t fpga_read(uint8_t index) {
    if (index == 0x3B || index == 0x4E || index == 0x3E) return 1;
    if (index == 0x4B || index == 0x4C) {
        int ch = index == 0x4C ? 2 : 1;
        if (rd_ch != ch) {
            rd_ch = ch;
            rd_n = 0;
            make_record(ch);
        }
        int n = rd_n++;
        return n < 2 ? 0 : (uint16_t)(uint8_t)rec[n - 2 < (int)SELFCAL_N ? n - 2 : (int)SELFCAL_N - 1];
    }
    return 0;
}

// Everything a step changes, to compare before and after
struct snap {
    struct scope_channel c[2];
    struct scope_trigger t;
    struct scope_info si;
    bool gen_on;
    enum gen_shape shape;
    double freq;
    long amp, off;
    int duty, sym;
    unsigned load;
    struct ilv_cal trims;
    int32_t lev[2];  // each channel's DC trigger level: a position change clamps it
};

static void take(struct snap *s) {
    scope_channel(1, &s->c[0]);
    scope_channel(2, &s->c[1]);
    s->lev[0] = scope_level_dc_uv(1);
    s->lev[1] = scope_level_dc_uv(2);
    scope_trigger(&s->t);
    scope_info(&s->si);
    s->gen_on = gen_is_on();
    s->shape = gen_shape_now();
    s->freq = gen_freq();
    s->amp = gen_amplitude_mv();
    s->off = gen_offset_mv();
    s->duty = gen_duty();
    s->sym = gen_symmetry();
    s->load = gen_load_ohm();
    s->trims = *scope_ilv();
}

static bool same_ch(const struct scope_channel *a, const struct scope_channel *b) {
    return a->on == b->on && a->range == b->range && a->pos == b->pos && a->probe == b->probe;
}

static void why(const struct snap *a, const struct snap *b) {
    for (int k = 0; k < 2; k++) {
        if (!same_ch(&a->c[k], &b->c[k]))
            printf("  CH%d: on %d/%d range %d/%d pos %d/%d probe %d/%d\n", k + 1, a->c[k].on, b->c[k].on, a->c[k].range, b->c[k].range,
                   a->c[k].pos, b->c[k].pos, a->c[k].probe, b->c[k].probe);
    }
    printf("  trig src %d/%d edge %d/%d sweep %d/%d level %lld/%lld ac %d/%d running %d/%d tb %d/%d\n", a->t.source, b->t.source,
           a->t.falling, b->t.falling, a->t.sweep, b->t.sweep, (long long)a->t.level_uv, (long long)b->t.level_uv, a->t.ac, b->t.ac,
           a->si.running, b->si.running, a->si.timebase, b->si.timebase);
    printf("  DC levels CH1 %ld/%ld CH2 %ld/%ld\n", (long)a->lev[0], (long)b->lev[0], (long)a->lev[1], (long)b->lev[1]);
    printf("  gen on %d/%d shape %d/%d freq %g/%g amp %ld/%ld off %ld/%ld duty %d/%d sym %d/%d\n", a->gen_on, b->gen_on, a->shape,
           b->shape, a->freq, b->freq, a->amp, b->amp, a->off, b->off, a->duty, b->duty, a->sym, b->sym);
}

static bool same(const struct snap *a, const struct snap *b, bool trims) {
    return same_ch(&a->c[0], &b->c[0]) && same_ch(&a->c[1], &b->c[1]) &&
           a->t.source == b->t.source && a->t.falling == b->t.falling && a->t.sweep == b->t.sweep &&
           a->t.level_uv == b->t.level_uv && a->lev[0] == b->lev[0] && a->lev[1] == b->lev[1] && a->t.ac == b->t.ac &&
           a->si.running == b->si.running &&
           a->si.timebase == b->si.timebase && a->gen_on == b->gen_on && a->shape == b->shape && a->freq == b->freq &&
           a->amp == b->amp && a->off == b->off && a->duty == b->duty && a->sym == b->sym && a->load == b->load &&
           (!trims || memcmp(&a->trims, &b->trims, sizeof a->trims) == 0);
}

// A trigger level of n counts on a channel (at the probe tip), the source switched to it for the setting
static void level_counts(int ch, int n) {
    struct scope_channel c;
    scope_channel(ch, &c);
    scope_set_source(ch);
    scope_set_trigger_uv((int64_t)n * (int64_t)scope_range_mv(c.range) * c.probe * 1000 / 25);
}

static void user_state(int variant) {
    if (variant == 0 || variant == 2) {  // CH2 on, a trigger on it, a position on each, a slow timebase, Normal sweep
        scope_set_display(2, true);
        scope_set_range_ch(1, 4);
        scope_set_range_ch(2, 7);
        scope_set_source(2);
        scope_set_timebase(13);
        scope_set_sweep(SCOPE_SWEEP_NORMAL);
        scope_set_pos(1, 25);
        scope_set_pos(2, -75);
        gen_set_amplitude(700);
        gen_select_shape(GEN_SINE);
        if (variant == 2) {  // C3: levels beyond 4 div, valid only at these positions (position 0 would clamp them)
            level_counts(1, -125);
            level_counts(2, 170);
            CHECK(scope_level_dc_uv(1) != 0 && scope_level_dc_uv(2) != 0, "the far levels were taken");
        }
    } else {  // CH2 off, stopped, the generator on as a 700 mV ramp into 50 ohm (the image step runs at High-Z)
        scope_set_display(2, false);
        CHECK(gen_set_load(50), "50 ohm load taken");
        scope_set_range_ch(1, 8);
        scope_set_range_ch(2, 2);
        scope_set_timebase(5);
        scope_set_sweep(SCOPE_SWEEP_AUTO);
        scope_set_pos(1, -40);
        gen_set_amplitude(700);
        gen_set_offset(300);
        gen_set_symmetry(30);
        gen_shape(GEN_RAMP);
        gen_set_freq(250000);
        scope_run(false);
    }
}

static bool run_until_end(uint32_t *t, uint32_t limit) {
    for (uint32_t t0 = *t; *t - t0 < limit; *t += 20) {
        if (selfcal_poll(*t)) return true;
    }
    return false;
}

static void model_reset(unsigned long long seed) {
    memset(&U, 0, sizeof U);
    U.rng = seed;
    static const double mv1[10] = {-2.8, -3.2, -1.9, -3.4, -4.5, -11, 0.6, 3.4, 10, 20};
    static const double mv2[10] = {-2.8, -3.2, -2.6, -5.0, -6.9, -28, 4.6, 21.7, 65, 100};
    static const double vert[10] = {13, 13, 13, 12, 14, 10, 8, 30, 30, 30};
    for (int r = 0; r < 10; r++) {
        double mv = (double)scope_range_mv(r);
        U.off[0][r] = mv1[r] / (mv / 25);
        U.off[1][r] = mv2[r] / (mv / 25);
        U.dpc[0][r] = (double)scope_dac_per_count(1, r) * 1.05;
        U.dpc[1][r] = (double)scope_dac_per_count(2, r) * 0.96;
        U.gstep[r] = r >= 7 ? 0.0007 : 0.0014;
        U.gdiff0[r] = U.gstep[r] * vert[r];
    }
}

static void boot(void) {
    memset(regs, 0, sizeof regs);
    scope_init();
    gen_init();
    selfcal_hw_init();
}

int main(void) {
    FILE *f = fopen(FLASH_DUMP, "rb");
    if (!f || fseek(f, 0x7D800, SEEK_SET) || fread(rec_image, 1, sizeof rec_image, f) != sizeof rec_image) {
        printf("SKIP: no calibration record in %s\n", FLASH_DUMP);
        return 77;
    }
    fclose(f);

    // gen.c's load: at 50 ohm the figures are at the load, so the registers are those of twice them at High-Z
    boot();
    CHECK(gen_shape(GEN_SINE) && gen_set_amplitude(2000) && gen_set_offset(500), "High-Z levels");
    uint16_t hiz[3] = {regs[0x54], regs[0x5B], regs[0x56]};
    CHECK(gen_set_load(50) && gen_set_amplitude(1000) && gen_set_offset(250), "50 ohm levels");
    CHECK(regs[0x54] == hiz[0] && regs[0x5B] == hiz[1] && regs[0x56] == hiz[2], "50 ohm: %04X %04X %04X, want %04X %04X %04X",
          regs[0x54], regs[0x5B], regs[0x56], hiz[0], hiz[1], hiz[2]);
    CHECK(!gen_set_amplitude(GEN_AMP_MAX_MV) && gen_amp_max_mv() == GEN_AMP_MAX_MV / 2, "50 ohm: the limit halves");
    CHECK(gen_set_load(0) && gen_set_amplitude(GEN_AMP_MAX_MV) && gen_set_load(50) &&
              gen_amplitude_mv() == GEN_AMP_MAX_MV / 2, "switching to 50 ohm clamps the amplitude: %ld", gen_amplitude_mv());
    CHECK(!gen_set_load(75) && gen_load_ohm() == 50, "only High-Z or 50 ohm");
    gen_set_load(0);

    for (int variant = 0; variant < 3; variant++) {
        // the zero step
        boot();
        model_reset((variant == 2 ? 300 : 100) + (unsigned long long)variant);  // 102 gave this model's d5a 21 for 24 on 7-9
        user_state(variant);
        struct snap before, after;
        take(&before);
        uint32_t t = 1000;
        CHECK(selfcal_start(SELFCAL_ZERO, t), "variant %d: zero step starts: %s", variant, selfcal_message());
        CHECK(selfcal_active() && !gen_is_on(), "the generator is off while the inputs are zeroed");
        struct scope_channel c1, c2;
        scope_channel(2, &c2);
        CHECK(c2.on && c2.pos == 0, "CH2 on and both positions 0 for the step");
        bool ended = run_until_end(&t, 120000);
        CHECK(ended && selfcal_state() == SELFCAL_DONE, "zero step done: %s", selfcal_message());
        take(&after);
        CHECK(same(&before, &after, false), "variant %d: every setting back after the zero step", variant);
        if (!same(&before, &after, false)) why(&before, &after);
        bool moved = false;
        for (int r = 0; r < 10; r++) moved = moved || after.trims.r[r].zero[0] || after.trims.r[r].zero[1];
        CHECK(moved && after.trims.r[0].zero[0] < 0, "zero trims stored (10 mV CH1 %d)", after.trims.r[0].zero[0]);
        // with the trims in, 0 V reads 0 at every range and channel, and the DAC register carries them at any position
        double worst = 0;
        for (int r = 0; r < 10; r++) {
            for (int ch = 1; ch <= 2; ch++) {
                double left = U.off[ch - 1][r] - after.trims.r[r].zero[ch - 1] / U.dpc[ch - 1][r];
                if (fabs(left) > worst) worst = fabs(left);
                scope_set_range_ch(ch, r);
                struct scope_channel cc;
                scope_channel(ch, &cc);
                unsigned a = ch == 1 ? 0x202 : 0x222, bb = ch == 1 ? 0x242 : 0x262;
                int32_t ra = rec16(a + 2U * (unsigned)r), rb = rec16(bb + 2U * (unsigned)r);
                int32_t want = ra + (cc.pos + 75) * (rb - ra) / 150 + after.trims.r[r].zero[ch - 1];
                CHECK(regs[ch == 1 ? 0x50 : 0x51] == (uint16_t)want, "CH%d range %d: DAC %04X, want %04X", ch, r,
                      regs[ch == 1 ? 0x50 : 0x51], (uint16_t)want);
            }
        }
        CHECK(worst <= 0.4, "worst reading left %.2f counts", worst);
        // back to the user's state before the next run
        scope_set_range_ch(1, before.c[0].range);
        scope_set_range_ch(2, before.c[1].range);

        // a signal on CH2: refused, the trims as they were, every setting back
        struct ilv_cal trims_ok = after.trims;
        U.sig_pp = 25;
        take(&before);
        CHECK(selfcal_start(SELFCAL_ZERO, t), "starts again");
        ended = run_until_end(&t, 120000);
        take(&after);
        CHECK(ended && selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "CH2"), "refused: %s", selfcal_message());
        CHECK(same(&before, &after, true) && memcmp(&after.trims, &trims_ok, sizeof trims_ok) == 0, "refusal: all back, trims kept");
        U.sig_pp = 0;

        // the image step through the generator
        take(&before);
        CHECK(selfcal_start(SELFCAL_IMAGE, t), "image step starts: %s", selfcal_message());
        scope_channel(2, &c2);
        CHECK(!c2.on, "CH2 is off for the 250 MS/s mode");
        ended = run_until_end(&t, 120000);
        take(&after);
        CHECK(ended && selfcal_state() == SELFCAL_DONE, "image step done: %s", selfcal_message());
        CHECK(same(&before, &after, false), "variant %d: every setting and the generator back after the image step", variant);
        CHECK(selfcal_report()->image_done, "report");
        printf("variant %d image: d5a", variant);
        for (int r = 0; r < 10; r++) {
            int want = (const int[]){13, 13, 13, 12, 14, 10, 8, 24, 24, 24}[r];
            printf(" %d", after.trims.r[r].d5a);
            CHECK(abs(after.trims.r[r].d5a - want) <= 1, "range %d: d5a %d, want %d", r, after.trims.r[r].d5a, want);
        }
        printf("\n");
        CHECK(after.trims.r[0].zero[0] == trims_ok.r[0].zero[0], "the zero trims are untouched by the image step");

        // the image step with nothing on CH1: refused, everything back
        U.no_cable = true;
        take(&before);
        CHECK(selfcal_start(SELFCAL_IMAGE, t), "starts");
        ended = run_until_end(&t, 120000);
        take(&after);
        CHECK(ended && selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "no signal"), "no cable: %s", selfcal_message());
        CHECK(same(&before, &after, true), "no cable: all back");
        U.no_cable = false;

        // cancelled at several points of each step
        for (int step = 0; step < 2; step++) {
            for (uint32_t at = 40; at < 30000; at += 4300) {
                take(&before);
                selfcal_start((enum selfcal_step)step, t);
                for (uint32_t t0 = t; t - t0 < at; t += 20) selfcal_poll(t);
                if (!selfcal_active()) continue;
                selfcal_cancel();
                take(&after);
                CHECK(same(&before, &after, true), "variant %d step %d cancelled at %u ms: all back", variant, step, at);
                scope_channel(1, &c1);
            }
        }
    }

    // a unit whose generator levels are fixed (record fallback) cannot run the image step
    memset(rec_image, 0, sizeof rec_image);
    boot();
    struct snap before, after;
    take(&before);
    CHECK(!selfcal_start(SELFCAL_IMAGE, 0) && strstr(selfcal_message(), "fixed"), "fallback record: %s", selfcal_message());
    take(&after);
    CHECK(same(&before, &after, true), "a refused start changes nothing");

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
