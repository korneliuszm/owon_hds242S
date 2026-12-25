#include "trigout.h"

#include "gen.h"
#include "hot.h"
#include "log.h"
#include "scope.h"

// TRIG_OUT (3C): the terminal's signal, inverted, the cycle taken from the phase
#define OUT_PULSE 1U
#define OUT_CYCLE 2U
#define OUT_INVERT 4U
#define OUT_PHASE 8U
#define CLOCK_NS 8U

static const uint16_t levels_mv[TRIGOUT_LEVELS] = {1800, 2500, 3300};

static struct {
    uint8_t to, level;
    bool wave, inverted;
    uint16_t clocks;
    uint32_t wrote;  // width and mode as the gateware has them
} T = {.level = 2, .clocks = 625, .wrote = 625U << 16};  // 5 us: the terminal's slow release swallows a high pulse under about 2 us

static bool gen_source(void) {
    struct scope_trigger t;
    scope_trigger(&t);
    return t.gen;
}

// An arbitrary shape may cross its middle several times a period: its cycle is the phase's
static uint32_t wanted(void) {
    uint16_t m = T.to == TRIGOUT_COMP ? (T.wave ? OUT_CYCLE : OUT_PULSE) : 0U;
    if ((T.to != TRIGOUT_OFF || gen_lent()) && T.inverted) m |= OUT_INVERT;
    if (gen_shape_now() == GEN_ARB && ((m & 3U) == OUT_CYCLE || gen_source())) m |= OUT_PHASE;
    return (uint32_t)T.clocks << 16 | m;
}

FAST void trigout_poll(void) {
    uint32_t w;
    if (!scope_can_trgout() || (w = wanted()) == T.wrote) return;
    scope_trgout((uint16_t)w, (uint16_t)(w >> 16));
    T.wrote = w;
}

enum trigout_err trigout_set(enum trigout_to to) {
    if (!scope_can_trgout()) return TRIGOUT_NONE;
    if (to == T.to) return TRIGOUT_OK;
    if (to == TRIGOUT_GEN) {
        if (!gen_can_lend()) return TRIGOUT_NONE;
        if (gen_source()) return TRIGOUT_BOTH;
        if (!gen_lend(levels_mv[T.level])) return TRIGOUT_ON;
    } else if (T.to == TRIGOUT_GEN) {
        gen_lend(0);
    }
    T.to = (uint8_t)to;
    trigout_poll();
    log_printf("trigger out: %s", to == TRIGOUT_GEN ? "Gen Out" : to == TRIGOUT_COMP ? "the terminal" : "off");
    return TRIGOUT_OK;
}

enum trigout_to trigout(void) { return (enum trigout_to)T.to; }

bool trigout_set_wave(bool wave) {
    if (!scope_can_trgout()) return false;
    T.wave = wave;
    trigout_poll();
    return true;
}
bool trigout_wave(void) { return T.wave; }

bool trigout_set_width(uint32_t ns) {
    if (ns < TRIGOUT_NS_MIN || ns > TRIGOUT_NS_MAX || !scope_can_trgout()) return false;
    T.clocks = (uint16_t)((ns + CLOCK_NS / 2U) / CLOCK_NS);
    trigout_poll();
    return true;
}
uint32_t trigout_width(void) { return T.clocks * CLOCK_NS; }

// Still so while Gen Out ramps down on its way back to the generator
static bool pulse_on(void) { return gen_lent() && (gen_is_on() || gen_ramping()); }

enum trigout_err trigout_set_level(unsigned i) {
    if (i >= TRIGOUT_LEVELS || !scope_can_trgout()) return TRIGOUT_NONE;
    if (i == T.level) return TRIGOUT_OK;
    if (pulse_on()) return TRIGOUT_ON;
    T.level = (uint8_t)i;
    if (T.to == TRIGOUT_GEN) gen_lend(levels_mv[i]);
    return TRIGOUT_OK;
}
unsigned trigout_level(void) { return T.level; }
int trigout_level_mv(unsigned i) { return i < TRIGOUT_LEVELS ? levels_mv[i] : 0; }

enum trigout_err trigout_set_inverted(bool on) {
    if (!scope_can_trgout()) return TRIGOUT_NONE;
    if (on != T.inverted && pulse_on()) return TRIGOUT_ON;  // its idle would jump
    T.inverted = on;
    trigout_poll();
    return TRIGOUT_OK;
}
bool trigout_inverted(void) { return T.inverted; }

enum trigout_err trigout_source_gen(void) {
    if (!scope_can_trgout() || !gen_present()) return TRIGOUT_NONE;
    if (T.to == TRIGOUT_GEN) return TRIGOUT_BOTH;
    if (!scope_set_source_gen()) return TRIGOUT_KIND;
    trigout_poll();
    return TRIGOUT_OK;
}

const char *trigout_why(enum trigout_err e) {
    static const char *const why[] = {"", "Not available", "Switch Gen Out off first", "Source Gen or Gen Out, not both",
                                      "Source Gen: Edge and Nth edge only"};
    return why[e];
}

void trigout_end(void) {
    if (gen_lent()) gen_output(false);  // nor the generator after it
    if (T.to != TRIGOUT_OFF) trigout_set(TRIGOUT_OFF);
    gen_wait();
    trigout_poll();
}

void trigout_relocked(void) { T.wrote = 125U << 16; }

void trigout_lost(void) {
    T.to = TRIGOUT_OFF;
    T.wrote = 125U << 16;
}
