// Self calibration (selfcal.c, selfcal_hw.c) under our gateware: scope.c, deepread.c and gen.c on its Verilated core,
// the ADC a model of the unit behind the registers (offsets that FE_POS moves, half B's gain, the generator's sine).
// The image step whole; the zero step's first correction, as its records are 160 ms each; the wait
// between two reads; a cancel and a refusal.
// Above all every setting comes back, and nothing is kept but a whole step's trims.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen.h"
#include "gw_model.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "selfcal.h"
#include "selfcal_hw.h"
#include "synth_record.h"

uint8_t rec_image[0x674];
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static uint16_t regs[256];  // as written last: the ADC's model sits between two bus accesses
static uint32_t ms_ahead;

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
// The zero step's records last 160 ms: taken ten times faster behind the backend (DIV, 2,500 there), as many values of
// the same level and noise. The image step's divider, 1, stays
#define SHORTER 10U
static bool shorter;
void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    if (index == 0x12) {
        shorter = value >= 100;
        if (shorter) value /= SHORTER;
    }
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis() + ms_ahead; }
void board_watchdog_feed(void) {}
static bool watched;  // waits(): selfcal.c asks this right before each read, which must find a record since the last one
static unsigned n_reads, n_stale;
bool res_replying(void) {
    static uint16_t last;
    uint16_t n = gw_read(0x19);
    if (watched) n_reads++, n_stale += n_reads > 1 && n == last;
    last = n;
    return false;
}
static unsigned n_halves;
void log_printf(const char *fmt, ...) {
    n_halves += strstr(fmt, "half B") != NULL;
    if (!getenv("GW_DEBUG")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---- the unit: offsets in counts at 0 V, half B's gain error to be trimmed away (steps of 1/1024) ----

static const double offset[2] = {6, -4};
#define GAIN_STEPS 7  // half B this many steps too weak
#define DPC 24.0      // position DAC units a count (synth_record.h)

static double noise(void) {  // about a count peak to peak
    static uint32_t x = 2463534242U;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return (double)(x & 0xFFFF) / 65536.0 - 0.5;
}

static uint8_t conv(double v) { return (uint8_t)(int8_t)(v > 127 ? 127 : v < -128 ? -128 : floor(v + 0.5)); }

static double tone_counts, tone_clocks;  // set by the test's loop: the generator's sine on CH1

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double pos = (SYNTH_POS_A + SYNTH_POS_B) / 2.0;
    double a = offset[0] - (regs[0x62] - pos) / DPC, b = offset[1] - (regs[0x63] - pos) / DPC;
    if (regs[0x50] & 0x20) {  // CH1 to both halves: B half a clock later
        double w = tone_clocks > 0 ? 2 * M_PI / tone_clocks : 0, t = fmod((double)clock, tone_clocks > 0 ? tone_clocks : 1);
        b = (a + tone_counts * sin(w * (t + 0.5))) * 1024.0 / (1024 + GAIN_STEPS);
        a += tone_counts * sin(w * t);
    }
    s->a_rise = s->a_fall = conv(a + noise());
    s->b_rise = s->b_fall = conv(b + noise());
}

static void tone(void) {
    tone_counts = gen_is_on() ? (double)gen_amplitude_mv() / 2 / ((double)scope_range_mv(sc.ch1.range) / 25) : 0;
    tone_clocks = 125e6 / gen_freq();
}

// ---- everything a step changes, to compare ----

struct snap {
    struct scope_channel c[2];
    struct scope_trigger t;
    unsigned tb;
    bool running, gen_on;
    enum scope_acq acq;
    uint32_t depth;
    enum gen_shape shape;
    double freq;
    long amp, off;
    unsigned load;
};
static struct snap take(void) {
    struct snap s;
    struct scope_info si;
    memset(&s, 0, sizeof s);
    scope_channel(1, &s.c[0]);
    scope_channel(2, &s.c[1]);
    scope_trigger(&s.t);
    scope_info(&si);
    s.tb = si.timebase, s.running = si.running, s.gen_on = gen_is_on();
    s.acq = scope_acq(), s.depth = scope_depth();
    s.shape = gen_shape_now(), s.freq = gen_freq(), s.amp = gen_amplitude_mv(), s.off = gen_offset_mv();
    s.load = gen_load_ohm();
    return s;
}
static bool same(const struct snap *a, const struct snap *b) {
    bool ok = a->tb == b->tb && a->running == b->running && a->gen_on == b->gen_on && a->acq == b->acq &&
              a->depth == b->depth && a->shape == b->shape && a->freq == b->freq && a->amp == b->amp &&
              a->off == b->off && a->load == b->load && a->t.kind == b->t.kind && a->t.hold_ns == b->t.hold_ns &&
              a->t.sweep == b->t.sweep && a->t.source == b->t.source && a->t.level_uv == b->t.level_uv &&
              a->t.level2_uv == b->t.level2_uv;
    for (int k = 0; k < 2; k++) {
        ok = ok && a->c[k].range == b->c[k].range && a->c[k].uv == b->c[k].uv && a->c[k].pos == b->c[k].pos && a->c[k].on == b->c[k].on &&
             a->c[k].input == b->c[k].input && a->c[k].bwl == b->c[k].bwl;
    }
    return ok;
}

// The main loop until the step ends or DONE says so. Time is skipped once a record is in: the waits themselves are
// longer than the model can run
static void run_until(bool (*done)(void)) {
    for (unsigned pass = 0; selfcal_active() && pass < 4000 && !(done && done()); pass++) {
        tone();
        do scope_poll();
        while (fpga_read(0x60) & 0x100);  // an attenuator's pause
        // The tone triggers at once and its record takes 32 us; without one (or a small one) all of a fresh record's time
        // (Auto's own wait, 100 ms or 12 divisions' 120, is the MCU's milliseconds, the rest the record's)
        uint64_t fresh = 125ULL * gw_ms_ns() + (scope_fresh_ms() - 100U) * 1000000ULL / (shorter ? SHORTER : 1U);
        uint64_t end = gw_time_ns() + (tone_counts > 25 ? 300000U : fresh);
        while (gw_time_ns() < end) scope_poll();
        ms_ahead += 1500;
        selfcal_poll(board_millis());
    }
}

static void user_state(void) {
    CHECK(scope_set_vdiv_uv(1, 83000) && scope_set_vdiv_uv(2, 150000));  // fine ones, of 100 and 200 mV/div
    scope_set_timebase(12);
    scope_set_pos(1, 25), scope_set_pos(2, -50);
    CHECK(scope_set_acq(SCOPE_ACQ_HRES) && scope_set_depth(32768));
    scope_set_trigger2_uv(-1000000000);  // the bottom: over 4 div below 0 V, past what a centred trace allows
    scope_set_trigger_uv(0);  // inside the tone, so that it triggers: else each record waits for Auto
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_holdoff(1000000));
    CHECK(gen_set_load(50) && gen_set_amplitude(700) && gen_set_offset(200) && gen_set_freq(50000));
    CHECK(gen_shape(GEN_SQUARE) && gen_is_on());
}

static bool corrected(void) { return scope_ilv()->r[0].zero[0] != 0; }

static struct ilv_cal trimmed(void) {  // gain trims as the image step finds them, where it hasn't run
    struct ilv_cal c = *scope_ilv();
    for (int r = 0; r < ILV_RANGES; r++)
        if (!c.r[r].d5a) c.r[r].d5a = GAIN_STEPS;
    CHECK(scope_set_ilv(&c));
    return *scope_ilv();
}

static void image(void) {
    puts("image step");
    struct snap before = take();
    CHECK(selfcal_start(SELFCAL_IMAGE, board_millis()));
    CHECK(scope_acq() == SCOPE_ACQ_SAMPLE && scope_depth() == SELFCAL_N && (fpga_read(0x50) & 0x2F) == 0x23);
    run_until(NULL);
    struct snap after = take();
    printf("%s\n", selfcal_message());
    CHECK(selfcal_state() == SELFCAL_DONE && same(&before, &after));
    for (int r = 0; r < ILV_RANGES; r++) {
        int d = scope_ilv()->r[r].d5a;
        printf(" %d", d);
        CHECK(abs(d - GAIN_STEPS) <= 2);
    }
    printf("  (half B %d steps weak), the halves' offsets logged %u times\n", GAIN_STEPS, n_halves);
    CHECK(n_halves >= 1);
}

static void zero(void) {  // on image()'s trims, or as many, which it must give back
    const struct ilv_cal found = trimmed();
    struct snap before = take();
    puts("zero step: the first correction, then a cancel");
    CHECK(selfcal_start(SELFCAL_ZERO, board_millis()));
    run_until(corrected);
    const struct ilv_trim z = scope_ilv()->r[0];
    printf("zero trims %d and %d for offsets of %g and %g counts%s%s\n", z.zero[0], z.zero[1], offset[0], offset[1],
           selfcal_active() ? "" : ": ", selfcal_active() ? "" : selfcal_message());
    CHECK(selfcal_active() && fabs(z.zero[0] / DPC - offset[0]) < 1.2 && fabs(z.zero[1] / DPC - offset[1]) < 1.2);
    CHECK(fpga_read(0x62) == (SYNTH_POS_A + SYNTH_POS_B) / 2 + z.zero[0]);
    selfcal_cancel();
    struct snap after = take();
    CHECK(same(&before, &after) && memcmp(scope_ilv(), &found, sizeof found) == 0);  // nothing of it kept
}

// The wait between two reads itself, not skipped: with the user's level off the tone a record waits for Auto's own
// trigger, and none may be read twice (hw_settle)
static void waits(void) {
    struct snap before = take();
    puts("image step, the level off the tone");
    long level = scope_level_dc_uv(1);
    scope_set_trigger_uv(1000000000);  // the top of the screen
    CHECK(selfcal_start(SELFCAL_IMAGE, board_millis()));
    selfcal_poll(board_millis());  // the first range
    tone();
    do scope_poll();
    while (fpga_read(0x60) & 0x100);
    ms_ahead += 1500;
    scope_poll();
    scope_force_trigger();  // the first one needs no wait
    gw_run_us(100);
    scope_poll();
    watched = true;
    for (unsigned ms = 0; selfcal_active() && n_reads < 2 && ms < 500; ms++) {
        selfcal_poll(board_millis());
        if (n_reads == 1) gw_adc_source(NULL, NULL);  // the second need only come: no sine a clock meanwhile
        gw_run_us(gw_ms_ns() / 1000U);
        scope_poll();
    }
    gw_adc_source(adc, NULL);
    watched = false;
    printf("%u reads, %u of them of a record already read\n", n_reads, n_stale);
    CHECK(selfcal_active() && n_reads == 2 && n_stale == 0);
    selfcal_cancel();
    scope_level_dc_restore(1, level);
    struct snap after = take();
    CHECK(same(&before, &after));
}

static void refused(void) {
    const struct ilv_cal found = trimmed();
    struct snap before = take();
    puts("no cable: refused");
    CHECK(selfcal_start(SELFCAL_IMAGE, board_millis()));
    gw_adc_source(NULL, NULL);
    run_until(NULL);
    struct snap after = take();
    printf("%s\n", selfcal_message());
    CHECK(selfcal_state() == SELFCAL_FAILED && same(&before, &after) && memcmp(scope_ilv(), &found, sizeof found) == 0);
}

struct part {
    const char *name;
    void (*run)(void);
};

static const struct part parts[] = {
    {"image", image},
    {"zero", zero},
    {"waits", waits},
    {"refused", refused},
};
#define PARTS (sizeof parts / sizeof parts[0])

static bool wanted(int argc, char **argv, const char *name) {  // the parts named, all of them without a name
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], name)) return true;
    return argc < 2;
}

int main(int argc, char **argv) {
    synth_record(rec_image, sizeof rec_image);
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    gw_adc_source(adc, NULL);
    sc.ch1.range = 3, sc.ch1.uv = 100000, sc.ch2.range = 4, sc.ch2.uv = 200000;
    scope_init();
    CHECK(scope_hw == &scope_hw_fh && scope_own_trims() && scope_can_selfcal());
    gen_set_group(scope_gen_group());
    gen_init();
    scope_settled();
    selfcal_hw_init();
    user_state();

    struct ilv_cal d0 = {.d0 = 1};
    CHECK(!scope_set_ilv(&d0) && ilv_is_zero(scope_ilv()));  // no D0 in ours: refused, not stored as if it did something

    unsigned ran = 0;
    for (unsigned i = 0; i < PARTS; i++) {
        if (!wanted(argc, argv, parts[i].name)) continue;
        parts[i].run();
        ran++;
    }
    CHECK(ran == (argc < 2 ? PARTS : (unsigned)argc - 1U));  // a name that fits none would pass for nothing
    CHECK(gw_bus_errors() == 0);
    printf("%lu ms of scope time\n", (unsigned long)gw_millis());
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
