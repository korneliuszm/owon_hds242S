// trigout.c and gen.c's lending of Gen Out on a fake FPGA: when each output is taken or refused, the registers it
// writes, and Gen Out's level through its model (GEN_AMP at once, GEN_OFFSET behind a filter of 1 to 200 ms): switching
// the trigger's pulse on and off, turned round at any moment, with a main loop of any pace, keeps both its levels within
// 0 V and the level chosen, and its idle a logic low; a ramp never holds the caller up but where it is waited for.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cal.h"
#include "gen.h"
#include "scope.h"
#include "trigout.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static unsigned writes;
static int fails, checks;
#define CHECK(c)                                                          \
    do {                                                                  \
        checks++;                                                         \
        if (!(c)) printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c), fails++; \
    } while (0)

// ---- the output: 10 codes of 56 a millivolt above 20000 - 5 an mV here, 5 codes of 5B an mV ----

#define ZERO 20000
static double filtered = ZERO;  // 56 behind its filter
static double tau = 4;          // of that filter, ms
static double lowest, highest, idle;  // the lower and the higher of the output's two levels since they were cleared, in mV
static bool inverted;
static int shut;                // the group: 0 open
static bool dead;

static double volts(bool top) {
    if (!regs[0x90]) return 0;  // off: 56's code, at 0 V once the filter has followed
    return (ZERO - filtered) / 5 + (top ? 0.5 : -0.5) * regs[0x5B] / 5;
}
static void look(void) {
    lowest = fmin(lowest, volts(false));
    highest = fmax(highest, volts(true));
    idle = fmax(idle, volts(inverted));
}
void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    writes++;
    look();
}
uint16_t fpga_read(uint8_t index) { return dead ? 0xFFFF : regs[index]; }
static uint32_t ms;
uint32_t board_millis(void) {
    filtered += (regs[0x56] - filtered) * (1 - exp(-1 / tau));
    look();
    return ms++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static int group(bool open) { return open ? shut : 0; }

static void w16(unsigned at, int v) { rec_image[at] = (uint8_t)v, rec_image[at + 1] = (uint8_t)(v >> 8); }
static void w32(unsigned at, int v) { w16(at, v), w16(at + 2, v >> 16); }
static void record(void) {  // one range, 100 mVpp to 5 Vpp at 5 codes an mV; offset -5 codes an mV
    memset(rec_image, 0, sizeof rec_image);
    memcpy(rec_image, "HDS25S", 6);
    memcpy(rec_image + 0x3C, "HDS2-25-2S_1", 12);
    rec_image[0x7E] = 1;
    w16(0x46A, 1);
    w16(0x46C, 0x0A8C);
    w16(0x476, 100), w16(0x478, 500), w16(0x47A, 5000), w16(0x47C, 25000);
    w32(0x4A0, -2500), w32(0x4A4, ZERO + 12500), w32(0x4A8, 2500), w32(0x4AC, ZERO - 12500);
}

// ---- the scope: only what trigout.c asks ----

static bool can = true, source_gen;
static enum scope_trig_kind kind;
static uint16_t mode, width;
bool scope_can_trgout(void) { return can; }
void scope_trgout(uint16_t m, uint16_t w) { mode = m, width = w; }
void scope_trigger(struct scope_trigger *t) { memset(t, 0, sizeof *t), t->gen = source_gen; }
bool scope_set_source_gen(void) { return source_gen = kind == SCOPE_TK_EDGE || kind == SCOPE_TK_NTH; }

static void terminal(void) {
    trigout_poll();
    CHECK(mode == 0 && trigout() == TRIGOUT_OFF && trigout_width() == 5000);
    CHECK(trigout_set(TRIGOUT_COMP) == TRIGOUT_OK && mode == 1 && width == 625);
    CHECK(trigout_set_wave(true) && mode == 2);
    CHECK(gen_select_shape(GEN_ARB));
    trigout_poll();
    CHECK(mode == 10);  // a library shape: the phase
    gen_select_shape(GEN_SINE);
    trigout_poll();
    CHECK(mode == 2 && trigout_set_inverted(true) == TRIGOUT_OK && mode == 6);
    CHECK(trigout_set_width(500000) && width == 62500 && !trigout_set_width(500001) && !trigout_set_width(7));
    CHECK(trigout_set_width(1001) && width == 125 && trigout_set_wave(false) && mode == 5);
    trigout_end();
    CHECK(trigout() == TRIGOUT_OFF && mode == 0);
    CHECK(trigout_set_inverted(false) == TRIGOUT_OK);
    can = false;
    CHECK(trigout_set(TRIGOUT_COMP) == TRIGOUT_NONE && !trigout_set_width(80) && trigout_source_gen() == TRIGOUT_NONE);
    can = true;
}

static void clear_seen(void) { lowest = highest = idle = 0; }

// The main loop: a pass every `pace` ms, until the ramp is over. How long it took
static uint32_t pass(unsigned pace) {
    for (unsigned k = 0; k < pace; k++) board_millis();
    gen_poll();
    trigout_poll();
    return ms;
}
static uint32_t over(unsigned pace) {
    uint32_t t = ms;
    while (gen_ramping() && ms - t < 10000) pass(pace);
    CHECK(!gen_ramping());
    return ms - t;
}
// Within 3 mV: the ramp's last step, and what eight times the slowest filter leaves of the generator's -2.5 V
static bool in_bounds(int mv) { return lowest > -3 && highest < mv + 3 && (inverted || idle < mv * 0.125 + 2); }

// Every filter time, level, polarity and pace of the main loop; after the generator's own -2.5 V; turned round midway
static void ramps(void) {
    static const double taus[] = {1, 4, 20, 50, 100, 200};
    static const unsigned paces[] = {1, 7, 60, 400};
    uint32_t seed = 1;
    for (unsigned n = 0; n < 6 * 3 * 2 * 4; n++) {
        tau = taus[n % 6];
        unsigned pace = paces[n / 36];
        inverted = n / 18 & 1U;
        int mv = trigout_level_mv(n / 6 % 3);
        trigout_end();
        CHECK(trigout_set_inverted(inverted) == TRIGOUT_OK && trigout_set_level(n / 6 % 3) == TRIGOUT_OK);
        gen_set_amplitude(100), gen_set_offset(-2500);
        gen_shape(GEN_SINE);
        for (int k = 0; k < 2000; k++) board_millis();
        gen_output(false);
        CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK);
        clear_seen();
        gen_output(true);
        CHECK(gen_is_on() && gen_ramping() && regs[0x90] == 0);  // not before the generator's -2.5 V has gone
        if (n & 1U) {  // switched off and on while it waits: it still waits
            pass(20);
            gen_output(false), gen_output(true);
            pass(1);
            CHECK(gen_is_on() && gen_ramping() && regs[0x90] == 0);
        }
        uint32_t up = over(pace);
        CHECK(regs[0x90] == 1 && regs[0x5B] == 5 * mv && in_bounds(mv));
        for (int k = 0; k < 2000; k++) board_millis();
        CHECK(fabs(volts(false)) < 2 && fabs(volts(true) - mv) < 2);
        if (pace == 7 && !inverted && mv == 3300) printf("filter %3.0f ms: on in %u ms, the idle to %.0f mV", tau, up, idle);
        clear_seen();
        gen_output(false);
        CHECK(!gen_is_on() && regs[0x90] == 1);
        uint32_t down = over(pace);
        CHECK(regs[0x90] == 0 && regs[0x5B] == 0 && regs[0x56] == ZERO && in_bounds(mv));
        if (pace == 7 && !inverted && mv == 3300) printf("; off in %u, to %.0f; lowest %.2f\n", down, idle, lowest);
        for (int k = 0; k < 12; k++) {
            gen_output(k % 2 == 0);
            seed = seed * 1103515245U + 12345U;
            for (uint32_t until = ms + (seed >> 16) % 900U; ms < until;) pass(pace);
        }
        CHECK(in_bounds(mv));
        over(pace);
        CHECK(!gen_is_on() && regs[0x90] == 0);
    }
    trigout_end();
    tau = 4;
    inverted = false;
    CHECK(trigout_set_inverted(false) == TRIGOUT_OK && gen_set_offset(0));
}

// What comes in the middle of a ramp
static void midway(void) {
    CHECK(trigout_set_level(2) == TRIGOUT_OK && trigout_set_inverted(true) == TRIGOUT_OK);
    for (int up = 0; up < 2; up++) {
        // Another output chosen: the idle's polarity and Gen Out stay until it is down, then the generator, if asked for
        for (int next = 0; next < 2; next++) {
            CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK);
            gen_output(true);
            if (!up) over(5);
            else for (uint32_t t = ms; ms - t < 1700;) pass(5);
            CHECK(regs[0x90] == 1 && gen_ramping() == up);
            uint32_t t = ms;
            CHECK(trigout_set(TRIGOUT_OFF) == TRIGOUT_OK && ms - t < 20);
            CHECK(trigout() == TRIGOUT_OFF && gen_lent() == 3300 && !gen_is_on() && regs[0x90] == 1 && mode == 4);
            CHECK(trigout_set_level(0) == TRIGOUT_ON && trigout_set_inverted(false) == TRIGOUT_ON);
            if (next) CHECK(gen_shape(GEN_RAMP));
            CHECK(gen_is_on() == next && regs[0x8B] == 5);
            over(5);
            CHECK(!gen_lent() && mode == 0 && regs[0x90] == next && regs[0x8B] == (next ? 2 : 0));
            gen_shape(GEN_SINE);
            gen_output(false);
        }
        // Gen Out chosen again meanwhile: lent on, off until asked for
        CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK);
        gen_output(true);
        over(5);
        trigout_set(TRIGOUT_OFF);
        pass(50);
        CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK && !gen_is_on());
        if (up) gen_output(true);
        over(5);
        CHECK(gen_lent() == 3300 && gen_is_on() == up && regs[0x90] == up);
        // A power-off or a hand-over waits, bounded, and the generator doesn't follow
        uint32_t t = ms;
        trigout_set(TRIGOUT_OFF);
        gen_output(true);
        if (!up) gen_output(false);
        trigout_end();
        CHECK(ms - t < 1500 && !gen_lent() && !gen_is_on() && regs[0x90] == 0 && mode == 0);
    }
    // The gateware goes silent or loses its registers in the middle: nothing is written, nothing waits
    for (int silent = 0; silent < 2; silent++) {
        CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK);
        gen_output(true);
        for (uint32_t t = ms; ms - t < 1700;) pass(5);
        CHECK(gen_ramping() && regs[0x90] == 1);
        if (silent) dead = true;
        else regs[0x90] = 0;
        unsigned was = writes;
        for (int k = 0; k < 100; k++) pass(5);
        CHECK(writes == was);
        CHECK(gen_lost() && !gen_ramping() && !gen_is_on());
        trigout_lost();
        uint32_t t = ms;
        trigout_end();
        CHECK(ms - t < 20 && writes == was);
        dead = false;
        gen_recover();
        trigout_set_inverted(false);
    }
    // A lock put the terminal's registers back
    CHECK(trigout_set(TRIGOUT_COMP) == TRIGOUT_OK && mode == 1);
    mode = 0;
    trigout_relocked();
    trigout_poll();
    CHECK(mode == 1);
    trigout_end();
}

static void gen_out(bool inv) {
    inverted = inv;
    CHECK(trigout_set_inverted(inv) == TRIGOUT_OK);
    gen_shape(GEN_SQUARE);  // the generator on: refused, nothing changed
    CHECK(gen_is_on() && trigout_set(TRIGOUT_GEN) == TRIGOUT_ON && gen_is_on() && !gen_lent() && trigout() == TRIGOUT_OFF);
    gen_output(false);
    for (unsigned i = 0; i < TRIGOUT_LEVELS; i++) {
        CHECK(trigout_set_level(i) == TRIGOUT_OK);
        unsigned was = writes;
        CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK && !gen_is_on() && gen_lent() == trigout_level_mv(i));
        // The generator's own settings change without a write, and nothing but its output switch turns it on
        CHECK(gen_shape(GEN_RAMP) && gen_set_amplitude(1234) && gen_set_offset(100) && gen_set_freq(5000) && gen_set_duty(30));
        CHECK(!gen_uart("U", 9600) && !gen_debug_freq(1e6));
        CHECK(writes == was && !gen_is_on() && regs[0x90] == 0 && regs[0xB8] == 1);
        int mv = trigout_level_mv(i);
        gen_output(true);
        over(5);
        CHECK(gen_is_on() && regs[0x90] == 1 && regs[0xB8] == 0 && regs[0x8B] == 5 && regs[0x5B] == 5 * mv);
        CHECK(trigout_set_level((i + 1) % TRIGOUT_LEVELS) == TRIGOUT_ON && trigout_set_inverted(!inv) == TRIGOUT_ON);
        gen_output(false);
        over(5);
        CHECK(!gen_is_on() && regs[0x90] == 0 && gen_lent() == mv);
        gen_output(true);  // given back while on: down first
        over(5);
        CHECK(trigout_set(TRIGOUT_COMP) == TRIGOUT_OK && !gen_is_on() && regs[0x90] == 1);
        over(5);
        CHECK(!gen_lent() && regs[0x90] == 0 && regs[0x8B] != 5);
        trigout_end();
        CHECK(gen_shape_now() == GEN_RAMP && gen_amplitude_mv() == 1234);
        gen_output(true);  // the generator as it was set meanwhile
        CHECK(regs[0x8B] == 2 && regs[0x5B] == 5 * 1234 && regs[0x56] == ZERO - 500);
        gen_output(false);
    }
    CHECK(trigout_set_inverted(false) == TRIGOUT_OK);
}

int main(void) {
    record();
    gen_set_group(group);
    gen_init();
    CHECK(!gen_levels_fixed() && gen_can_lend() && !gen_is_on());
    terminal();
    gen_out(false);
    gen_out(true);
    ramps();
    midway();

    // One or the other: the generator as the trigger's source, or Gen Out for the pulse
    CHECK(trigout_source_gen() == TRIGOUT_OK && source_gen && trigout_set(TRIGOUT_GEN) == TRIGOUT_BOTH);
    CHECK(gen_select_shape(GEN_ARB));
    trigout_poll();
    CHECK(mode == 8);  // the source's cycle by the phase too
    gen_select_shape(GEN_SINE);
    source_gen = false;
    kind = SCOPE_TK_RUNT;
    CHECK(trigout_source_gen() == TRIGOUT_KIND && !source_gen);
    kind = SCOPE_TK_NTH;
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK && trigout_source_gen() == TRIGOUT_BOTH);

    // The gateware lost its registers: off, nothing written, the generator back
    gen_output(true);
    over(5);
    dead = true;
    unsigned was = writes;
    CHECK(gen_lost() && !gen_is_on());
    trigout_lost();
    CHECK(writes == was && trigout() == TRIGOUT_OFF && !gen_lent());
    dead = false;
    gen_recover();
    CHECK(regs[0x90] == 0 && regs[0x56] == ZERO);

    // A group that can't open keeps it off; a fallback record or no generator: not offered
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK);
    shut = -1;
    gen_output(true);
    over(5);
    CHECK(!gen_is_on() && regs[0x90] == 0);
    trigout_end();
    shut = 0;
    gen_init();
    w16(0x46A, 0);
    gen_init();
    CHECK(gen_levels_fixed() && trigout_set(TRIGOUT_GEN) == TRIGOUT_NONE && trigout() == TRIGOUT_OFF);
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
