#include "selfcal_hw.h"

#include <string.h>

#include "deepread.h"
#include "gen.h"
#include "log.h"
#include "scope.h"
#include "selfcal.h"
#include "timebase.h"
#include "uart_scpi.h"
#include "usb.h"
#include "res.h"

// What a step changes, kept to put it back (the generator's too, as the screen and SCPI left it)
static struct {
    uint8_t range[2], trig_source;
    bool ch2_on, running, gen_on;
    int16_t pos[2];
    uint8_t input[2];  // coupling and bandwidth limit: DC and none while measuring
    bool bwl[2];
    bool peak;  // Acquire > Mode: sample while measuring
    int32_t level[2];  // DC trigger levels: setting the positions to 0 clamps them to +-4 div of 0
    unsigned tb;
    enum scope_sweep sweep;
    enum gen_shape shape;
    double freq;
    long amp_mv, off_mv;
    int duty, symmetry;
    unsigned load;  // the image step's figures are at High-Z
    bool gen_changed;
} sv;

static enum selfcal_step step_now;

static void note_text(char *why, size_t cap, const char *text) {
    size_t n = 0;
    for (; text[n] && n + 1 < cap; n++) why[n] = text[n];
    why[n] = 0;
}

static void hw_end(void *ctx);

static bool hw_begin(void *ctx, enum selfcal_step step, char *why, size_t cap) {
    (void)ctx;
    step_now = step;
    struct scope_channel c1, c2;
    struct scope_info si;
    struct scope_trigger t;
    int tb = timebase_find(step == SELFCAL_ZERO ? 10e-3 : 2e-6);  // 10 ms/div: 160 ms of record; 2 us: 250 MS/s
    if (tb < 0) return false;
    if (step == SELFCAL_IMAGE && !gen_present()) {
        note_text(why, cap, "This step needs the generator,\nwhich this model lacks");
        return false;
    }
    if (step == SELFCAL_IMAGE && gen_levels_fixed()) {
        note_text(why, cap, "Generator amplitude is fixed\n(the unit's record is not usable)");
        return false;
    }
    scope_channel(1, &c1);
    scope_channel(2, &c2);
    scope_info(&si);
    scope_trigger(&t);
    sv.range[0] = c1.range;
    sv.range[1] = c2.range;
    sv.pos[0] = c1.pos;
    sv.pos[1] = c2.pos;
    sv.input[0] = c1.input;
    sv.input[1] = c2.input;
    sv.bwl[0] = c1.bwl;
    sv.bwl[1] = c2.bwl;
    sv.peak = scope_peak();
    sv.level[0] = scope_level_dc_uv(1);
    sv.level[1] = scope_level_dc_uv(2);
    sv.ch2_on = c2.on;
    sv.running = si.running;
    sv.tb = si.timebase;
    sv.sweep = t.sweep;
    sv.trig_source = t.source;
    sv.gen_on = gen_is_on();
    sv.shape = gen_shape_now();
    sv.freq = gen_freq();
    sv.amp_mv = gen_amplitude_mv();
    sv.off_mv = gen_offset_mv();
    sv.duty = gen_duty();
    sv.symmetry = gen_symmetry();
    sv.load = gen_load_ohm();
    sv.gen_changed = false;
    if (sv.gen_on) {  // nothing drives the inputs while they are being zeroed or the tone is being set up
        gen_output(false);
        sv.gen_changed = true;
    }
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // also runs; positions can only be set while running
    scope_set_pos(1, 0);
    scope_set_pos(2, 0);
    for (int ch = 1; ch <= 2; ch++) {
        scope_set_input(ch, SCOPE_IN_DC);
        scope_set_bwl(ch, false);
    }
    if (sv.peak) scope_set_peak(false);
    scope_set_display(2, step == SELFCAL_ZERO);
    scope_set_timebase((unsigned)tb);
    struct scope_window w;
    scope_window(&w);
    double want = step == SELFCAL_IMAGE ? SELFCAL_RATE_HZ : SELFCAL_ZERO_RATE_HZ;  // the analyses assume these
    if (w.rate_hz != want || w.len != SELFCAL_N) {
        note_text(why, cap, "Unexpected sample rate");
        hw_end(ctx);  // a refused step gets no end(): put things back here
        return false;
    }
    if (step == SELFCAL_IMAGE) {
        gen_set_load(0);
        gen_set_offset(0);
        gen_set_freq(SELFCAL_TONE_HZ);
        sv.gen_changed = true;
    }
    log_printf("self calibration: %s step", step == SELFCAL_ZERO ? "zero" : "image");
    return true;
}

static void hw_end(void *ctx) {
    (void)ctx;
    if (sv.gen_changed) {
        gen_output(false);
        gen_select_shape(sv.shape);
        gen_set_freq(sv.freq);
        gen_set_load(sv.load);  // before the figures, which are at this load
        gen_set_amplitude(sv.amp_mv);
        gen_set_offset(sv.off_mv);
        gen_set_duty(sv.duty);
        gen_set_symmetry(sv.symmetry);
        if (sv.gen_on) gen_output(true);
    }
    scope_set_range_ch(1, sv.range[0]);
    scope_set_range_ch(2, sv.range[1]);
    scope_set_timebase(sv.tb);
    scope_set_display(2, sv.ch2_on);
    scope_set_sweep(sv.sweep);  // runs
    if (sv.trig_source == 2) scope_set_source(2);
    scope_set_pos(1, sv.pos[0]);
    scope_set_pos(2, sv.pos[1]);
    for (int ch = 1; ch <= 2; ch++) {
        scope_set_input(ch, (enum scope_input)sv.input[ch - 1]);
        scope_set_bwl(ch, sv.bwl[ch - 1]);
    }
    if (sv.peak) scope_set_peak(true);
    scope_level_dc_restore(1, sv.level[0]);  // after the positions: valid only at those
    scope_level_dc_restore(2, sv.level[1]);
    if (!sv.running) scope_run(false);
    log_printf("self calibration: settings restored");
}

static unsigned hw_range_mv(void *ctx, int r) {
    (void)ctx;
    return scope_range_mv(r);
}
static const char *hw_range_name(void *ctx, int r) {
    (void)ctx;
    return scope_range_name(r);
}
static bool hw_set_range(void *ctx, int r) {
    (void)ctx;
    bool ok = scope_set_range_ch(1, r);
    return (step_now == SELFCAL_IMAGE || scope_set_range_ch(2, r)) && ok;  // the zero step moves both channels
}

// The record buffer is lent to a USB or USART0 reply while one is going out
static bool hw_ready(void *ctx) {
    (void)ctx;
    return !res_replying();
}

static const int8_t *hw_read(void *ctx, int ch) {
    (void)ctx;
    return deep_read(ch, deep_buffer(), DEEP_LEN) == (int)DEEP_LEN ? deep_buffer() : NULL;
}

static const struct ilv_cal *hw_trims(void *ctx) {
    (void)ctx;
    return scope_ilv();
}
static bool hw_set_trims(void *ctx, const struct ilv_cal *t) {
    (void)ctx;
    return scope_set_ilv(t);
}
static float hw_dac_per_count(void *ctx, int ch, int r) {
    (void)ctx;
    return scope_dac_per_count(ch, r);
}

// The sine's amplitude; the first call loads it and turns the output on (Gen Out is connected by then)
static bool hw_gen_amp(void *ctx, int mv) {
    (void)ctx;
    if (!gen_set_amplitude(mv)) return false;
    if (!gen_is_on() || gen_shape_now() != GEN_SINE) return gen_shape(GEN_SINE);
    return true;
}

static const struct selfcal_ops ops = {NULL,         hw_begin,    hw_end,      hw_range_mv,  hw_range_name, hw_set_range,
                                       hw_ready,     hw_read,     hw_trims,    hw_set_trims, hw_dac_per_count, hw_gen_amp};

void selfcal_hw_init(void) { selfcal_init(&ops); }
