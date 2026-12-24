#include "selfcal_hw.h"

#include <string.h>

#include "deepread.h"
#include "gen.h"
#include "log.h"
#include "scope.h"
#include "selfcal.h"
#include "timebase.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "usb.h"
#include "res.h"

// What a step changes, kept to put it back (the generator's too, as the screen and SCPI left it)
static struct {
    uint32_t uv[2];  // V/div
    uint8_t trig_source;
    bool ch2_on, running, gen_on;
    int16_t pos[2];
    uint8_t input[2];  // coupling and bandwidth limit: DC and none while measuring
    bool bwl[2];
    bool trig_gen;        // the trigger's source is the generator's cycle
    bool segs;            // segments, off while measuring
    enum scope_acq acq;   // Acquire > Mode: sample while measuring, 8000 values
    uint32_t depth;
    enum scope_trig_kind kind;  // Edge, no holdoff: Auto then waits for no limit of theirs
    uint32_t hold_ns;
    int32_t level[2], level2[2];  // DC trigger levels: setting the positions to 0 clamps them to +-4 div of 0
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
static double want_hz;  // the records' rate
static int noted;       // the range whose halves' offset is logged

static void note_text(char *why, size_t cap, const char *text) {
    size_t n = 0;
    for (; text[n] && n + 1 < cap; n++) why[n] = text[n];
    why[n] = 0;
}

static void hw_end(void *ctx);

static bool hw_begin(void *ctx, enum selfcal_step step, char *why, size_t cap) {
    (void)ctx;
    if (!scope_can_selfcal()) {  // nothing changed yet: no hw_end
        note_text(why, cap, "Not in this build: the ADC's or\nthe front end's lines are shut");
        return false;
    }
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
    if (step == SELFCAL_IMAGE && !gen_can_play()) {
        note_text(why, cap, "This step needs the generator,\nwhose lines this build keeps shut");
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
    sv.uv[0] = c1.uv;
    sv.uv[1] = c2.uv;
    sv.pos[0] = c1.pos;
    sv.pos[1] = c2.pos;
    sv.input[0] = c1.input;
    sv.input[1] = c2.input;
    sv.bwl[0] = c1.bwl;
    sv.bwl[1] = c2.bwl;
    sv.segs = scope_segments_on();
    sv.acq = scope_acq();
    sv.depth = scope_depth();
    sv.kind = t.kind;
    sv.hold_ns = t.hold_ns;
    sv.level[0] = scope_level_dc_uv(1);
    sv.level[1] = scope_level_dc_uv(2);
    sv.level2[0] = scope_level2_dc_uv(1);
    sv.level2[1] = scope_level2_dc_uv(2);
    sv.ch2_on = c2.on;
    sv.running = si.running && !si.stopping;
    sv.tb = si.timebase;
    sv.sweep = t.sweep;
    sv.trig_source = t.source;
    sv.trig_gen = t.gen;
    if (step == SELFCAL_IMAGE) trigout_end();  // it needs the generator: Gen Out isn't lent again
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
    gen_wait();  // the pulse's ramp, also one already going down
    scope_set_segments(false);
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // also runs; positions can only be set while running
    scope_set_pos(1, 0);
    scope_set_pos(2, 0);
    for (int ch = 1; ch <= 2; ch++) {
        scope_set_input(ch, SCOPE_IN_DC);
        scope_set_bwl(ch, false);
    }
    if (sv.acq != SCOPE_ACQ_SAMPLE) scope_set_acq(SCOPE_ACQ_SAMPLE);
    if (sv.depth != SELFCAL_N) scope_set_depth(SELFCAL_N);
    if (sv.kind != SCOPE_TK_EDGE) scope_set_trig_kind(SCOPE_TK_EDGE);
    if (sv.hold_ns) scope_set_holdoff(0);
    scope_set_display(2, step == SELFCAL_ZERO);
    scope_set_timebase((unsigned)tb);
    want_hz = step == SELFCAL_IMAGE ? SELFCAL_RATE_HZ : SELFCAL_ZERO_RATE_HZ;  // the analyses assume these
    noted = -1;
    if (scope_timebase_rate_hz((unsigned)tb) != want_hz || scope_depth_format() != SELFCAL_N) {  // the next record's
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
    scope_set_vdiv_uv(1, sv.uv[0]);
    scope_set_vdiv_uv(2, sv.uv[1]);
    scope_set_timebase(sv.tb);
    scope_set_display(2, sv.ch2_on);
    scope_set_sweep(sv.sweep);  // runs
    if (sv.trig_source == 2) scope_set_source(2);
    if (sv.trig_gen) scope_set_source_gen();
    scope_set_pos(1, sv.pos[0]);
    scope_set_pos(2, sv.pos[1]);
    for (int ch = 1; ch <= 2; ch++) {
        scope_set_input(ch, (enum scope_input)sv.input[ch - 1]);
        scope_set_bwl(ch, sv.bwl[ch - 1]);
    }
    if (sv.acq != SCOPE_ACQ_SAMPLE) scope_set_acq(sv.acq);
    if (sv.depth != SELFCAL_N) scope_set_depth(sv.depth);
    if (sv.segs) scope_set_segments(true);
    if (sv.hold_ns) scope_set_holdoff(sv.hold_ns);
    if (sv.kind != SCOPE_TK_EDGE) scope_set_trig_kind(sv.kind);
    scope_level_dc_restore(1, sv.level[0]);  // after the positions: valid only at those
    scope_level_dc_restore(2, sv.level[1]);
    scope_level2_dc_restore(1, sv.level2[0]);
    scope_level2_dc_restore(2, sv.level2[1]);
    if (!sv.running) scope_stop_now();  // stopped (or stopping) before: at once, no fresh record awaited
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

// Our gateware's record starts with half A: how far half B's mean is off, once a range. Nothing trims it (a DB3 trim is
// whole counts, set by hand); the log gives the figure (docs/internals.md "Self calibration")
static void note_halves(const int8_t *x) {
    struct scope_channel c;
    scope_channel(1, &c);
    if (c.range == noted) return;
    noted = c.range;
    int32_t d = 0;
    for (unsigned i = 0; i < SELFCAL_N; i += 2) d += x[i + 1] - x[i];
    log_printf("self calibration: %s: half B %ld/100 of a count from half A", scope_range_name(c.range),
               (long)(d * 100 / (int32_t)(SELFCAL_N / 2U)));
}

static const int8_t *hw_read(void *ctx, int ch) {
    (void)ctx;
    struct scope_window w;
    scope_window(&w);  // of the record there is: ours keeps the last setup's until a new one is complete
    if (w.rate_hz != want_hz || w.len != SELFCAL_N) return NULL;
    if (deep_read(ch, deep_buffer(), DEEP_LEN) != (int)DEEP_LEN) return NULL;
    if (step_now == SELFCAL_IMAGE && scope_own_trims()) note_halves(deep_buffer());
    return deep_buffer();
}

// Stock's records are in by the step's own waits. Ours in Auto first waits for its trigger (scope_fresh_ms has that),
// and its last pass and the poll's period come on top
static uint32_t hw_settle(void *ctx, uint32_t ms) {
    (void)ctx;
    uint32_t need = scope_own_trims() ? scope_fresh_ms() + 100U : 0U;
    return need > ms ? need : ms;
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
                                       hw_ready,     hw_read,     hw_trims,    hw_set_trims, hw_dac_per_count, hw_gen_amp,
                                       hw_settle};

void selfcal_hw_init(void) { selfcal_init(&ops); }
