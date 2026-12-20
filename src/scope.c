// Scope screen: stock's FPGA boot setup (docs/re/fpga-registers.md, "Sequences"), in the order
// of the stock boot logged over SWD (out/firmware/swd-boot.log lines 1-234, generator table left out).
#include "scope.h"

#include "board.h"
#include "cal.h"
#include "fpga.h"
#include "ilv.h"
#include "log.h"
#include "scope_priv.h"
#include "timebase.h"

#include <string.h>

static uint16_t rec16(uint32_t off) { return (uint16_t)(CAL_REC[off] | CAL_REC[off + 1] << 8); }
static int16_t rec_s16(uint32_t off) { return (int16_t)rec16(off); }

// Record offsets (fpga-registers.md, "Calibration record"); 2 bytes per range, range 0 = 10 mV ... 9 = 10 V
#define REC_TRIM_CH1 0x282U   // reg 0x59, used as stored
#define REC_TRIM_CH2 0x2A2U   // reg 0x5A with both channels on
#define REC_TRIM_HALF 0x668U  // signed: reg 0x5A = 0x59 + this with CH1 alone (stock 0802317E)
#define REC_POS_A_CH1 0x202U  // position DAC at -3 div (pos -75 counts); 0x242: at +3 div
#define REC_POS_B_CH1 0x242U
#define REC_POS_A_CH2 0x222U
#define REC_POS_B_CH2 0x262U
#define REC_IL_A 0x4B0U  // interleave offset (reg 0xB3 with CH1 alone) at pos -75 and +75
#define REC_IL_B 0x4B8U
#define REC_D0 0x1EAU

#define COUNTS_PER_DIV 25
#define RANGE_COUNT 10
#define ATT_FROM 5  // 500 mV and up have the attenuator bit in reg 0x2A set (stock's table 0804705C, byte 0)
// Stock switches the attenuator (a change of 0x2A) between a 0xAE/0x7F pulse: both 1, 100 ms before 0x2A and 0x58
// are written, back to 0 about 400 ms after that from the main loop (08015E1C, 080235C8; swept in emulation)
#define RELAY_SETTLE_MS 100U
#define RELAY_HOLD_MS 400U

static const struct {
    const char *name;
    uint16_t mv;
    uint8_t gain;  // reg 0x58 code at the BNC (fpga-registers.md, channel front end), same for CH2
} ranges[RANGE_COUNT] = {
    {"10mV", 10, 3},   {"20mV", 20, 0}, {"50mV", 50, 2}, {"100mV", 100, 6}, {"200mV", 200, 4},
    {"500mV", 500, 3}, {"1V", 1000, 0}, {"2V", 2000, 1}, {"5V", 5000, 6},   {"10V", 10000, 4},
};

// Stock's values on this unit (swd-boot.log, sweep-vdiv.txt), used only if the record looks wrong
static const uint16_t fb_trim[RANGE_COUNT] = {0x3B5, 0x3AA, 0x3B3, 0x3AC, 0x3B5, 0x3AE, 0x3B3, 0x3AF, 0x3AC, 0x3A7};
static const uint16_t fb_trim_ch2[RANGE_COUNT] = {0x3AA, 0x3AD, 0x3AD, 0x3AC, 0x3A8, 0x3AB, 0x3B0, 0x3AC, 0x3AA, 0x39F};
static const uint16_t fb_pos_ch1[RANGE_COUNT] = {0x3AAF, 0x3AA5, 0x3A79, 0x3A43, 0x39CA,
                                        0x3AB0, 0x3AA3, 0x3A89, 0x3A3C, 0x39C8};
#define FB_TRIM_HALF (-15)
#define FB_POS_CH2 0x3E7BU  // at CH2's boot setting, 100 mV and -50 counts
#define FB_IL (-9)
#define FB_D0 0x12U

// Stock's saved settings on this unit: CH1 1 V DC, trigger 480 mV rising auto (AC level 0); CH2 off at 100 mV, -2 div
// (the probes are ours: 10X)
static struct chan ch1 = {6, 0, 480000, true, SCOPE_PROBE_DEFAULT, 0, SCOPE_IN_DC, false, 6},
                   ch2 = {3, -50, 0, false, SCOPE_PROBE_DEFAULT, 0, SCOPE_IN_DC, false, 3};
static struct {
    uint8_t source;
    bool falling;
    bool ac;  // trigger coupling (settings +0x41 in stock)
    enum scope_sweep sweep;
} trig = {1, false, false, SCOPE_SWEEP_AUTO};

// The pass stock makes before its settings are loaded (swd-boot.log lines 22-53): fixed numbers
static const struct acq boot_defaults = {250, 0xFA0, 1, 300, 0xFC0, 0xFC0, 8000, -23, 1, 0, 0x96, 0};

#define TB_COUNT TIMEBASE_COUNT
#define TB_BOOT TIMEBASE_BOOT

static struct {
    bool ok, tdelay_ok;  // record parts plausible
    int16_t trim_half, il_a, il_b;
    uint8_t d0;
} cal;

static struct ilv_cal ilv;  // the unit's trims (ilv.h): zero = stock's registers
static uint8_t unit_tag[3];  // names this unit, from its calibration record: trims made on another are refused
static unsigned tb = TB_BOOT, tb_applied = TB_BOOT;
static bool running, ch2_applied;
static bool paused;  // the FPGA stopped for a host's record reads, the run state kept (scope_pause)
static struct {  // attenuator relays: reg 0x2A as written, and the pulse that switches them
    uint16_t att;
    bool armed, pulsing;  // armed once the boot setup is done (stock's boot pulses nothing)
    uint32_t off_at;
} relay;

// Horizontal position (docs/re/horizontal-position.md): h in display columns, 25 per division,
// positive = trigger left of centre; the time is kept so a timebase change keeps the trigger where it was
#define ROLL_H 50  // what stock forces while rolling
static enum scope_roll roll_mode = SCOPE_ROLL_AUTO;

// Timebase > Mode: Auto rolls from 100 ms/div as stock; Roll from 20 ms/div; Normal never (both seen on the scope)
static bool rolls(unsigned t) {
    if (roll_mode == SCOPE_ROLL_AUTO) return timebase_roll(t);
    return roll_mode == SCOPE_ROLL_ON && t >= TIMEBASE_ROLL_FORCE_FIRST && t < TB_COUNT;
}
static int32_t hoff, roll_h, h_win;  // setting at tb; the value shown while rolling; the window on screen
static int64_t hoff_ps;
static bool roll_on;
static struct {  // the capture's setup, at Stop
    bool valid, one;
    unsigned tb;
    int32_t h;
} cap;
static struct {  // stopped pan: the window over the stored record
    bool on;
    int32_t start;
    uint16_t first, last;
} pan;
static int roll_reg = -1;  // last reg 0x26, -1 before the first setup
static uint16_t layers;  // last reg 0x03
static bool roll_restart;  // a V/div change while rolling: restart at roll_restart_at, as stock (080236B0)
static uint32_t roll_restart_at;
static struct scope_info info;

#ifdef __arm__
#define TRACE_LEN 1U  // on the scope, a word: the boot check runs on the host (scope_boot_check.py), RAM item 5
#else
#define TRACE_LEN 256U  // the boot setup is 220 writes (scope_boot_check.py)
#endif
static volatile uint32_t trace[TRACE_LEN];
static uint32_t trace_n;

static void wr(uint8_t reg, uint16_t v) {
    fpga_write(reg, v);
    if (trace_n < TRACE_LEN) trace[trace_n++] = ((uint32_t)reg << 16) | v;
}

static void wr32(uint8_t reg, uint32_t v) {  // low half first, as stock
    wr(reg, (uint16_t)v);
    wr((uint8_t)(reg + 1), (uint16_t)(v >> 16));
}

static uint32_t rd32(uint8_t reg) { return fpga_read(reg) | (uint32_t)fpga_read((uint8_t)(reg + 1)) << 16; }

static void wait_ms(uint32_t ms) {
    uint32_t t0 = board_millis();
    while (board_millis() - t0 < ms) board_watchdog_feed();
}

static bool two(void) { return ch1.on && ch2.on; }
static struct chan *chan_of(int ch) { return ch == 2 ? &ch2 : &ch1; }

static uint16_t trim(uint8_t range) { return cal.ok ? rec16(REC_TRIM_CH1 + 2U * range) : fb_trim[range]; }
static uint16_t trim_ch2(uint8_t range) { return cal.ok ? rec16(REC_TRIM_CH2 + 2U * range) : fb_trim_ch2[range]; }

static const struct ilv_trim *ilv_now(void) { return &ilv.r[ch1.range < ILV_RANGES ? ch1.range : ILV_RANGES - 1]; }
// Reg D0 as stock's: the record's phase byte, signed and kept within +-64 (the factory menu's limit), plus the trim
static uint16_t d0_value(void) {
    if (!ilv.d0) return cal.d0;  // as stock wrote it, whatever the byte
    int v = (int8_t)cal.d0 + ilv.d0;
    return (uint8_t)(v > 64 ? 64 : v < -64 ? -64 : v);
}

// Linear between the record's DAC values at -75 and +75 counts; truncation as stock (matches every logged value).
// The unit's zero trim (Self calibration) is added last: zero = stock's value.
static uint16_t pos_dac(int ch, const struct chan *c) {
    int32_t zero = ilv.r[c->range < ILV_RANGES ? c->range : ILV_RANGES - 1].zero[ch - 1];
    if (!cal.ok) return (uint16_t)((ch == 1 ? fb_pos_ch1[c->range] : FB_POS_CH2) + zero);
    int32_t a = rec16((ch == 1 ? REC_POS_A_CH1 : REC_POS_A_CH2) + 2U * c->range);
    int32_t b = rec16((ch == 1 ? REC_POS_B_CH1 : REC_POS_B_CH2) + 2U * c->range);
    return (uint16_t)(a + (c->pos + 3 * COUNTS_PER_DIV) * (b - a) / (6 * COUNTS_PER_DIV) + zero);
}

// Position DAC units per count of the channel's range (the record's two points; this unit's values when it is
// implausible): how far a zero trim moves the trace
static const float fb_dac_per_count[RANGE_COUNT] = {1.86f, 3.71f, 9.28f, 18.45f, 36.67f, 1.87f, 3.71f, 7.44f, 18.55f, 37.61f};
float scope_dac_per_count(int ch, int range) {
    if (range < 0 || range >= RANGE_COUNT) return 0;
    if (!cal.ok) return fb_dac_per_count[range];
    int32_t a = rec16((ch == 1 ? REC_POS_A_CH1 : REC_POS_A_CH2) + 2U * (unsigned)range);
    int32_t b = rec16((ch == 1 ? REC_POS_B_CH1 : REC_POS_B_CH2) + 2U * (unsigned)range);
    return (float)(a - b) / (6 * COUNTS_PER_DIV);
}

// Reg 29, 2 bits a channel (CH1 low): 1 DC, 0 AC, 2 GND. With CH2 off both fields carry CH1's, as stock (08012714):
// at 250 MS/s both ADC halves sample CH1 (review 2026-12-01)
static uint16_t input_reg(void) {
    static const uint8_t code[3] = {1, 0, 2};
    return (uint16_t)(code[ch1.input] | code[two() ? ch2.input : ch1.input] << 2);
}

static void fe_link(void) {
    wr(0x37, (uint16_t)ch1.pos);
    wr(0x38, (uint16_t)(two() ? ch2.pos : ch1.pos));
    wr(0x29, input_reg());
}

// One channel: both ADC halves follow CH1's range (0x5A = 0x59 + half); two: 0x5A is CH2's own trim
static void fe_trim(void) {
    uint16_t t = trim(ch1.range);
    wr(0x59, t);
    wr(0x5A, two() ? trim_ch2(ch2.range) : (uint16_t)(t + cal.trim_half + ilv_now()->d5a));
}

static uint16_t gain_code(void) {
    return (uint16_t)(ranges[ch1.range].gain | (ch2_applied ? ranges[ch2.range].gain << 3 : 0));
}

// Stock's pulse (08015E1C mode 0): after the trims, before 0x2A and 0x58; blocks as stock does (the watchdog is fed)
static void relay_pulse(void) {
    wr(0xAE, 1);
    wr(0x7F, 1);
    wait_ms(RELAY_SETTLE_MS);
    relay.off_at = board_millis() + RELAY_HOLD_MS;
    relay.pulsing = true;
}

// Stock's main loop ends the pulse (08015E1C mode 2); in every screen, so a switch away does not hold the coils on
void scope_relay_poll(void) {
    if (relay.pulsing && (int32_t)(board_millis() - relay.off_at) >= 0) scope_relay_release();
}

bool scope_relay_pulsing(void) { return relay.pulsing; }

void scope_relay_release(void) {
    if (!relay.pulsing) return;
    wr(0xAE, 0);
    wr(0x7F, 0);
    relay.pulsing = false;
}

// CH2's code joins 0x58 only once CH2's settings are applied, as at stock's boot (swd-boot.log line 57). The
// attenuator bits follow the ranges; the pulse comes only when they change (500 mV-10 V steps leave 0x2A alone).
static void fe_gain(void) {
    uint16_t att = (uint16_t)((ch1.range >= ATT_FROM ? 1U : 0U) | (ch2.range >= ATT_FROM ? 2U : 0U));
    if (relay.armed && att != relay.att) relay_pulse();
    wr(0x2A, att);
    relay.att = att;
    wr(0x58, gain_code());
}

// CH1 alone: B2 = 0, B3 = interleave offset at CH1's position, clip limits symmetric around it.
// Two channels: no interleave, full clip range (stock's CH2 on, sweep-channel.txt).
static void fe_interleave(void) {
    int32_t off = 0, m = 0x7F;
    if (!two()) {
        int32_t p = ch1.pos + 3 * COUNTS_PER_DIV;
        if (p < 0) p = -p;
        off = cal.il_a + (p * (cal.il_b - cal.il_a) / 2) / (3 * COUNTS_PER_DIV) + ilv_now()->db3;
        int32_t hi = 127 - off > 127 ? 127 : 127 - off;
        int32_t lo = -127 - off < -127 ? -127 : -127 - off;
        m = hi < -lo ? hi : -lo;
    }
    wr(0xB2, 0);
    wr(0xB3, (uint16_t)off);
    wr(0xB4, (uint16_t)m);
    wr(0xB5, (uint16_t)m);
    wr(0xB6, (uint16_t)-m);
    wr(0xB7, (uint16_t)-m);
}

// Stock keeps a level per channel and coupling (settings +0x44); in AC its counts exclude the position
// (080212C0, 08021454; emulated: an AC level stayed put when the position moved)
static int32_t *level_of(struct chan *c) { return trig.ac ? &c->trig_ac_uv : &c->trig_uv; }
static int level_pos(const struct chan *c) { return trig.ac ? 0 : c->pos; }

// Stock's 08021278 (cal.c): level counts + position, clamped, 12-count hysteresis on the edge's side
static void fe_levels(int ch) {
    struct chan *c = chan_of(ch);
    int16_t up, lo;
    cal_trig(*level_of(c), ranges[c->range].mv, level_pos(c), trig.falling, &up, &lo);
    wr(ch == 1 ? 0x33 : 0x35, (uint16_t)up);
    wr(ch == 1 ? 0x34 : 0x36, (uint16_t)lo);
}

static void fe_pos(int ch, bool zero) {
    wr(ch == 1 ? 0x50 : 0x51, zero ? 0 : pos_dac(ch, chan_of(ch)));
    fe_interleave();
}

// Stock's first pass per channel, before its settings load (swd-boot.log lines 3-21, 70-88): DAC 0
static void fe_prepass(int ch) {
    fe_link();
    fe_trim();
    fe_trim();
    fe_link();
    fe_pos(ch, true);
    fe_levels(ch);
}

// Stock's V/div apply (lines 54-69, 119-135); no relay-drive pulse (0xAE/0x7F), as at stock's boot
static void fe_apply(int ch) {
    if (ch == 2) ch2_applied = true;
    fe_trim();
    fe_gain();
    fe_link();
    fe_pos(ch, false);
    fe_levels(ch);
}

// 250 MS/s (0x14 = 2) only with one channel on; trigger delay from the record (08038EA4) per timebase
static void acq_of(unsigned t, int32_t h, struct acq *a) {
    struct timebase_acq w;
    timebase_acq_roll(t, !two(), rolls(t), &w);
    *a = (struct acq){w.div, w.start, w.step, w.count, w.pre, w.post, TIMEBASE_DEPTH, 0, w.mul, w.interp, 0,
                      w.roll ? 1 : 0};
    timebase_trigger(t, !two(), TIMEBASE_DEPTH, h, &a->pre, &a->post);
    struct cal_tdelay d;
    if (cal.tdelay_ok && cal_tdelay(CAL_REC, w.rate_msps, w.step, w.interp, true, h, &d)) {
        a->shift = d.shift;
        a->comp = d.r24;
    } else {
        timebase_fallback_shift(t, &a->shift, &a->comp);  // stock's on this unit, one channel
    }
}

static uint16_t chan_mask(void) { return (uint16_t)((ch1.on ? 1U : 0U) | (ch2.on ? 2U : 0U)); }

static void setup(const struct acq *a, uint16_t lay) {
    wr(0x27, chan_mask());
    wr(0x03, lay);
    layers = lay;
    if (roll_reg != a->roll) {  // stock writes the roll flag only when it changes
        wr(0x26, a->roll);
        roll_reg = a->roll;
    }
    wr(0x14, a->mul);
    wr32(0x12, a->div);
    wr32(0x22, (uint32_t)a->shift);
    wr32(0x1C, a->start);
    wr32(0x1E, a->step);
    wr32(0x20, a->count);
    wr32(0x15, a->pre);
    wr32(0x17, a->post);
    wr32(0x1A, a->len);
    wr(0x25, a->interp);
    wr(0x24, a->comp);
    wr(0x60, 0);
    wr(0x61, 0x12B);
    wr(0x6C, 0x400);
    wr(0x6E, 0);
    wr(0x70, 0);
    wr(0x6D, 0x400);
    wr(0x6F, 0);
    wr(0x71, 0);
    wr(0x10, 1);
    wr(0x27, chan_mask());
}

// A full setup: the offset in 15/17 (and 24 at interpolated timebases); rolling, stock keeps the last ones
// (here those of h = 0). It ends any stopped pan and capture.
static void setup_with(uint16_t lay) {
    struct acq a;
    h_win = rolls(tb) ? 0 : hoff;
    acq_of(tb, h_win, &a);
    setup(&a, lay);
    tb_applied = tb;
    cap.valid = false;
    pan.on = false;
    info.setup_ms = board_millis();
}

// Trace layer off while Single waits for its capture, as stock (080413AE); on otherwise
static void setup_current(void) { setup_with(trig.sweep == SCOPE_SWEEP_SINGLE ? 1 : 3); }

// Trigger word (08041BE8): edge bit 0, sweep bits 13:12, source bit 14; then coupling 0x2F (0 DC, 1 AC)
static void write_trigger(void) {
    wr32(0x31, (trig.falling ? 1U : 0U) | (uint32_t)trig.sweep << 12 | (uint32_t)(trig.source - 1) << 14);
    wr(0x2F, trig.ac ? 1U : 0U);
}

// ---- horizontal position ----

static bool roll_now(void) {
    bool r = running && rolls(tb);
    if (r && !roll_on) roll_h = ROLL_H;
    roll_on = r;
    return r;
}

// What the stopped record was taken with, for the pan
static void capture_note(void) {
    info.stops++;
    ch1.rec_range = ch1.range;
    ch2.rec_range = ch2.range;
    cap.valid = true;
    cap.one = !two();
    cap.tb = tb_applied;
    cap.h = h_win;
    pan.on = false;
}

// Stopped, the record can be panned at the timebase it was taken with when a column is a whole sample or more
static bool pannable(void) {
    return !running && cap.valid && cap.tb == tb && tb_applied == tb && cap.one == !two() && !rolls(tb) &&
           !timebase_interp(tb, cap.one);
}

static void hoff_limits(int32_t *lo, int32_t *hi) {
    if (pannable()) {
        struct timebase_pan p;
        timebase_pan(tb, cap.one, TIMEBASE_DEPTH, cap.h, hoff, &p);
        *lo = p.lo;
        *hi = p.hi;
    } else {
        timebase_hlimits(tb, !two(), TIMEBASE_DEPTH, lo, hi);
    }
}

static int32_t hclamp(int64_t h) {
    int32_t lo, hi;
    hoff_limits(&lo, &hi);
    return h < lo ? lo : h > hi ? hi : (int32_t)h;
}

static int64_t ps_of(int32_t h, unsigned t) {  // saturating: a large H at slow timebases passes 2^63
    int64_t col = (int64_t)timebase_col_ps(t);
    if (h > INT64_MAX / col) return INT64_MAX;
    if (h < -(INT64_MAX / col)) return -INT64_MAX;
    return h * col;
}

// After a timebase or channel change: the same trigger time in the new columns (truncated, as stock), clamped
// to the new limits; the time itself stays, so going back restores the column count
static void hoff_recompute(void) { hoff = hclamp(hoff_ps / (int64_t)timebase_col_ps(tb)); }

static void pan_apply(void) {
    struct timebase_pan p;
    timebase_pan(tb, cap.one, TIMEBASE_DEPTH, cap.h, hoff, &p);
    pan.on = true;
    pan.start = p.start;
    pan.first = p.first;
    pan.last = p.last;
    h_win = hoff;
    scope_deep_restore();  // the window over the stored record, then 11 = 1
}

// Running: a full setup. Stopped: the pan, where there is one; else it waits for Run.
static void hoff_commit(void) {
    if (running) {
        setup_current();
    } else if (pannable()) {
        pan_apply();
    }
}

// FNV-1a over the record, 24 bits, never 0 (0 means untagged)
static void compute_unit_tag(void) {
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < CAL_REC_LEN; i++) h = (h ^ CAL_REC[i]) * 16777619U;
    h = (h ^ h >> 24) & 0xFFFFFFU;
    if (!h) h = 1;
    unit_tag[0] = (uint8_t)h;
    unit_tag[1] = (uint8_t)(h >> 8);
    unit_tag[2] = (uint8_t)(h >> 16);
}

void scope_init(void) {
    compute_unit_tag();
    unsigned bad = cal_check(CAL_REC);
    cal.ok = !(bad & CAL_BAD_FRONT);
    cal.tdelay_ok = !(bad & CAL_BAD_TDELAY);
    cal.trim_half = cal.ok ? rec_s16(REC_TRIM_HALF) : FB_TRIM_HALF;
    cal.il_a = cal.ok ? rec_s16(REC_IL_A) : FB_IL;
    cal.il_b = cal.ok ? rec_s16(REC_IL_B) : FB_IL;
    cal.d0 = cal.ok ? CAL_REC[REC_D0] : FB_D0;
    info.fallbacks = (cal.tdelay_ok ? 0U : SCOPE_FB_SHIFT) | (cal.ok ? 0U : SCOPE_FB_RECORD);
    if (bad) {
        log_printf("cal record 0x%08lX: check %X, FALLBACK to stock's values on this unit for those parts", (unsigned long)REC_BASE, bad);
    } else {
        log_printf("cal record 0x%08lX plausible: values from it", (unsigned long)REC_BASE);
    }
    struct acq a;
    acq_of(TB_BOOT, 0, &a);
    log_printf("cal 59=%04X 5A=%04X 50=%04X 51=%04X B3=%04X D0=%02X 22=%d 24=%04X (stock: 03B3 03A4 3AA3 3E7B "
               "FFF7 12 -147 0000)",
               trim(ch1.range), (uint16_t)(trim(ch1.range) + cal.trim_half), pos_dac(1, &ch1), pos_dac(2, &ch2),
               (uint16_t)cal.il_a, cal.d0, (int)a.shift, a.comp);

    wr(0xB8, 1);  // generator off (complement of 0x90)
    wr(0xF8, 1);
    fe_prepass(1);
    setup(&boot_defaults, 1);
    fe_apply(1);
    fe_prepass(2);
    setup(&boot_defaults, 1);
    fe_apply(2);
    wr(0x27, chan_mask());
    fe_link();
    wr(0x2D, 0);  // run
    wr(0xD0, d0_value());
    wait_ms(2);
    wr(0xD1, 1);
    setup_with(1);  // stock's boot setups keep the trace layer off; its loop turns it on below
    setup_with(1);
    wr(0x2C, 0);  // XY off
    wr(0x76, 0);
    wr(0x2B, 0);  // sample mode
    write_trigger();  // CH1, rising, auto, DC
    fe_levels(1);
    fe_levels(2);
    wr(0x75, 0);  // no reference waveforms
    wr(0x90, 0);  // generator output off; its table and DACs are loaded by gen.c when asked
    wr(0xB8, 1);
    wr(0x03, 3);  // trace layer on, as stock's loop does in Auto (0802168A)
    layers = 3;
    wr(0xAE, 0);  // relay drive (likely) idle, as stock's loop leaves it
    wr(0x7F, 0);
    relay.armed = true;
    running = true;
    info.running = true;
    log_printf("scope_init: %lu writes, trace at 0x%08lX", trace_n, (uint32_t)(uintptr_t)trace);
}

// Stock's loop, every pass (08045528, emu-idle.log): period comparator D6/D7 (CH1), D8/D9 (CH2) from max/min,
// F2/F3 from E8/F1. Bypasses the trace, as the readout does. Without them a sine's noise counted as periods.
static void meas_levels(int16_t max, int16_t min, int k) {
    int16_t up, lo;
    cal_period_levels(max, min, &up, &lo);
    fpga_write((uint8_t)(0xD6 + 2 * k), (uint16_t)up);
    fpga_write((uint8_t)(0xD7 + 2 * k), (uint16_t)lo);
    fpga_write((uint8_t)(0xF2 + k), cal_edge_levels(fpga_read((uint8_t)(k ? 0xF1 : 0xE8))));
}

// Stock's 08021584: Auto shows TRIG or AUTo; Normal TRIG or READy, trace layer on at the first trigger;
// Single READy until the FPGA stops (0x3E = 1, likely), then STOP with the captured trace shown.
void scope_poll(void) {
    scope_relay_poll();
    if (roll_restart && !paused && (int32_t)(board_millis() - roll_restart_at) >= 0) {
        roll_restart = false;
        if (roll_now()) setup_current();  // the old samples were taken at the old V/div
    }
    uint16_t s = fpga_read(0x3E), t = fpga_read(0x3C);
    info.r3e = s;
    info.r3c = t;
    info.max = (int16_t)fpga_read(0x62);
    info.min = (int16_t)fpga_read(0x63);
    meas_levels(info.max, info.min, 0);
    meas_levels((int16_t)fpga_read(0x65), (int16_t)fpga_read(0x66), 1);
    info.polls++;
    if (t) info.trig_polls++;
    if (paused) {
        // 3E reads stopped while paused: the state stays what it was
    } else if (!running || s == 1) {
        if (running && trig.sweep == SCOPE_SWEEP_SINGLE) {
            running = false;
            info.running = false;
            wr(0x03, 3);
            layers = 3;
            capture_note();
            info.singles++;
            log_printf("single capture done (3E=1, 3C=%04X)", t);
        }
        info.state = SCOPE_STOP;
    } else if (trig.sweep == SCOPE_SWEEP_AUTO) {
        info.state = t ? SCOPE_TRIG : SCOPE_AUTO;
    } else if (trig.sweep == SCOPE_SWEEP_NORMAL && t) {
        if (layers != 3) {
            wr(0x03, 3);
            layers = 3;
        }
        info.state = SCOPE_TRIG;
    } else {
        info.state = SCOPE_READY;
    }
    if (info.polls <= 4) {
        log_printf("poll %lu: 3E=%04X 3C=%04X 62=%04X 63=%04X", info.polls, s, t, (uint16_t)info.max,
                   (uint16_t)info.min);
    }
}

// Reg 30 (stock's 08015A68): one frame without a trigger; Single then completes (3E = 1, scope_poll stops).
// Stock writes nothing while stopped.
bool scope_force_trigger(void) {
    if (!running) return false;
    wr(0x30, trig.source);
    info.forces++;
    return true;
}

void scope_run(bool run) {
    paused = false;
    if (run) {
        wr(0x2D, 0);
        setup_current();
    } else {
        wr(0x2D, 1);
        if (running) capture_note();
    }
    running = run;
    info.running = run;
    log_printf("%s at %s", run ? "run" : "stop", timebase_name(tb_applied));
}

// Back from another screen: both front ends, the trigger and its levels as set, then the acquisition running
// (stock's 0801050C(0) on :MODe OSC) or, stopped, the screen's window over the record kept
void scope_resume(bool run) {
    fe_apply(1);
    fe_apply(2);
    write_trigger();
    fe_levels(1);
    fe_levels(2);
    running = run;
    info.running = run;
    paused = false;
    if (run) {
        wr(0x2D, 0);
        setup_current();
    } else {
        wr(0x2D, 1);
        scope_deep_restore();  // stopped: the window only, as its stopped branch
    }
    log_printf("scope resumed (%s) at %s", run ? "run" : "stop", timebase_name(tb_applied));
}

bool scope_set_range_ch(int ch, int r) {
    struct chan *c = chan_of(ch);
    if (r < 0 || r >= RANGE_COUNT) {
        log_printf("CH%d V/div stays %s: no such range", ch, ranges[c->range].name);
        return false;
    }
    c->range = (uint8_t)r;
    fe_apply(ch);
    if (!running) {
        scope_deep_restore();  // the stored record redrawn at the new V/div (stock's 0804132C(1))
    } else if (roll_now()) {
        roll_restart = true;
        roll_restart_at = board_millis() + 300U;
    }
    log_printf("CH%d %s: 59=%04X 58=%04X 5%d=%04X", ch, ranges[r].name, trim(ch1.range), gain_code(),
               ch == 1 ? 0 : 1, pos_dac(ch, c));
    return true;
}

bool scope_set_range(int r) { return scope_set_range_ch(1, r); }

// Stock's :CH2:DISPlay ON/OFF (emulated, sweep-channel.txt): front end for the new channel set, then a full
// setup. OFF also rewrites B2-B7 for one channel, which stock leaves at the two-channel values.
bool scope_set_display(int ch, bool on) {
    if (ch != 2) return on;  // CH1 stays on
    if (on == ch2.on) return true;
    ch2.on = on;
    if (on) {
        fe_link();
        fe_trim();
        fe_link();
        fe_interleave();
        fe_levels(2);
    } else {
        fe_link();
        fe_trim();
        fe_trim();
        fe_link();
        fe_pos(2, false);
        fe_levels(2);
        if (trig.source == 2) {
            trig.source = 1;
            write_trigger();
        }
    }
    hoff_recompute();  // 125 MS/s with two channels: other limits
    if (running) {
        setup_current();
    }
    log_printf("CH2 %s: 27=%u", on ? "on" : "off", chan_mask());
    return true;
}

// Reg 2B: 0 sample, 1 peak detect (stock's acquire mode; the boot writes 0)
static bool peak;

// A new mode takes effect only from a restarted acquisition (2026-12-01: 2B alone changed nothing): Stop, Run, setup
void scope_set_peak(bool on) {
    peak = on;
    wr(0x2B, on ? 1 : 0);
    if (running) {
        wr(0x2D, 1);
        wr(0x2D, 0);
        setup_current();
        paused = false;
    }
}

bool scope_peak(void) { return peak; }

bool scope_set_roll(enum scope_roll m) {
    if (m > SCOPE_ROLL_OFF) return false;
    roll_mode = m;
    hoff_recompute();
    hoff_commit();  // a full setup, as a timebase change
    log_printf("roll mode %d%s", (int)m, rolls(tb) ? ", rolling" : "");
    return true;
}

enum scope_roll scope_roll_mode(void) { return roll_mode; }

bool scope_set_timebase(unsigned i) {
    if (i >= TB_COUNT) return false;
    tb = i;
    hoff_recompute();
    hoff_commit();
    log_printf("timebase %s%s%s", timebase_name(tb), rolls(tb) ? ", roll" : "", running ? "" : ", applies at run");
    return true;
}

void scope_timebase_step(void) { scope_set_timebase((tb + 1) % TB_COUNT); }

// Stock rewrites only 0x31 on an edge change; the thresholds move to the new edge's side here too
void scope_set_edge(bool falling) {
    trig.falling = falling;
    write_trigger();
    fe_levels(1);
    fe_levels(2);
    log_printf("trigger edge %s", falling ? "FALL" : "RISE");
}

bool scope_set_source(int ch) {
    if (ch != 1 && !(ch == 2 && ch2.on)) return false;
    trig.source = (uint8_t)ch;
    write_trigger();
    log_printf("trigger source CH%d", ch);
    return true;
}

// Stock (sweep-trigger.txt): trigger word, 0x2D = 0, full setup
void scope_set_sweep(enum scope_sweep s) {
    trig.sweep = s;
    write_trigger();
    wr(0x2D, 0);
    setup_current();
    running = true;
    info.running = true;
    paused = false;
    log_printf("trigger sweep %s", s == SCOPE_SWEEP_AUTO ? "AUTO" : s == SCOPE_SWEEP_NORMAL ? "NORMAL" : "SINGLE");
}

static int level_clamp(int pos, int n) {
    if (n + pos > 100) n = 100 - pos;
    if (n + pos < -100) n = -100 - pos;
    return n;
}

// Microvolts of n counts at a range (25 per division): exact, 400 uV a count at 10 mV/div
static int32_t counts_uv(int n, long vdiv_mv) { return (int32_t)((long long)n * vdiv_mv * 1000 / COUNTS_PER_DIV); }

// Kept to whole counts (stock: 250 mV at 200 mV/div reads back 248 mV, 3 mV at 10 mV/div 2.80 mV), the level
// within +-4 div on screen. At the probe tip, in microvolts.
void scope_set_trigger_uv(int64_t uv) {
    struct chan *c = chan_of(trig.source);
    long vdiv = ranges[c->range].mv;
    uv = uv > 50000000000LL ? 50000000000LL : uv < -50000000000LL ? -50000000000LL : uv;  // 50 kV: beyond 4 div at 10 kV/div
    int n = level_clamp(level_pos(c), cal_trig_counts(uv, vdiv * c->probe));
    *level_of(c) = counts_uv(n, vdiv);
    fe_levels(trig.source);
    log_printf("trigger level CH%d %ld uV at the BNC (%d counts, %s)", trig.source, (long)*level_of(c), n,
               trig.ac ? "AC" : "DC");
}

void scope_set_trigger_mv(int mv) { scope_set_trigger_uv((int64_t)mv * 1000); }

// Stock writes the source's levels only; both here, so a later source change finds the other one right
void scope_set_coupling(bool ac) {
    trig.ac = ac;
    fe_levels(1);
    fe_levels(2);
    write_trigger();
    log_printf("trigger coupling %s", ac ? "AC" : "DC");
}

bool scope_set_probe(int ch, int factor) {
    if ((ch != 1 && ch != 2) || (factor != 1 && factor != 10 && factor != 100 && factor != 1000)) return false;
    chan_of(ch)->probe = (uint16_t)factor;
    log_printf("CH%d probe %dX", ch, factor);
    return true;
}

// Stock's position change (fpga-registers.md "Vertical"): 37/38, 29, 50 or 51 (with B2-B7), levels. The level
// keeps its volts unless the new position pushes it past +-4 div. The AC level ignores the position.
bool scope_set_pos(int ch, int counts) {
    struct chan *c = chan_of(ch);
    if ((ch != 1 && ch != 2) || counts < -100 || counts > 100 || !running) return false;
    c->pos = (int16_t)counts;
    long vdiv = ranges[c->range].mv;
    int n = cal_trig_counts(c->trig_uv, vdiv), m = level_clamp(c->pos, n);
    if (m != n) c->trig_uv = counts_uv(m, vdiv);
    fe_link();
    fe_pos(ch, false);
    fe_levels(ch);
    log_printf("CH%d position %d counts: 5%d=%04X", ch, counts, ch == 1 ? 0 : 1, pos_dac(ch, c));
    return true;
}

int32_t scope_level_dc_uv(int ch) { return (ch == 1 || ch == 2) ? chan_of(ch)->trig_uv : 0; }

void scope_level_dc_restore(int ch, int32_t uv) {
    if (ch != 1 && ch != 2) return;
    struct chan *c = chan_of(ch);
    if (c->trig_uv == uv) return;
    c->trig_uv = uv;
    if (!trig.ac) fe_levels(ch);  // the AC level is what the registers carry in AC
}

const struct ilv_cal *scope_ilv(void) { return &ilv; }

uint32_t scope_unit_tag(void) { return (uint32_t)unit_tag[0] | (uint32_t)unit_tag[1] << 8 | (uint32_t)unit_tag[2] << 16; }

// Trims carrying another unit's tag; untagged ones (set by hand before the tag existed) and all-zero ones pass
bool scope_ilv_foreign(const struct ilv_cal *c) {
    return !ilv_is_zero(c) && (c->unit[0] | c->unit[1] | c->unit[2]) && memcmp(c->unit, unit_tag, sizeof unit_tag) != 0;
}

// The trims reach the FPGA through the registers stock writes them to: 5A and B3 again for CH1's range (no relay,
// no attenuator), D0 with its strobe when it moved. A bad record is refused.
bool scope_set_ilv(const struct ilv_cal *c) {
    if (!ilv_valid(c) || scope_ilv_foreign(c)) return false;
    bool d0_moved = c->d0 != ilv.d0;
    bool zero_moved[2];
    for (int k = 0; k < 2; k++) {
        const struct chan *ch = chan_of(k + 1);
        unsigned r = ch->range < ILV_RANGES ? ch->range : ILV_RANGES - 1;
        zero_moved[k] = c->r[r].zero[k] != ilv.r[r].zero[k];
    }
    ilv = *c;
    memcpy(ilv.unit, unit_tag, sizeof ilv.unit);  // trims in use are this unit's; none set, no tag
    if (ilv_is_zero(&ilv)) memset(ilv.unit, 0, sizeof ilv.unit);
    if (d0_moved) {
        wr(0xD0, d0_value());
        wait_ms(2);
        wr(0xD1, 1);
    }
    fe_trim();
    if (zero_moved[0]) fe_pos(1, false);  // the position DAC takes the zero trim (and rewrites B2-B7, unchanged)
    if (zero_moved[1]) fe_pos(2, false);
    fe_interleave();
    log_printf("interleave trims: %s b3 %d 5a %d, d0 %d", ranges[ch1.range].name, ilv_now()->db3, ilv_now()->d5a, ilv.d0);
    return true;
}

void scope_trigger(struct scope_trigger *t) {
    struct chan *c = chan_of(trig.source);
    t->source = trig.source;
    t->falling = trig.falling;
    t->sweep = trig.sweep;
    t->level_uv = (int64_t)*level_of(c) * c->probe;
    t->level_mv = (int)(t->level_uv >= 0 ? (t->level_uv + 500) / 1000 : -((-t->level_uv + 500) / 1000));
    t->ac = trig.ac;
}

void scope_info(struct scope_info *s) {
    *s = info;
    s->timebase = (uint8_t)tb;
    s->range = ch1.range;
}
const char *scope_vdiv_name(void) { return ranges[ch1.range].name; }
const char *scope_timebase_name(void) { return timebase_name(tb); }
int scope_trigger_mv(void) {
    struct scope_trigger t;
    scope_trigger(&t);
    return t.level_mv;
}

unsigned scope_range_count(void) { return RANGE_COUNT; }
bool scope_range_settable(int r) { return r >= 0 && r < RANGE_COUNT; }
uint32_t scope_range_mv(int r) { return scope_range_settable(r) ? ranges[r].mv : 0; }
const char *scope_range_name(int r) { return scope_range_settable(r) ? ranges[r].name : "?"; }
unsigned scope_timebase_count(void) { return TB_COUNT; }
uint64_t scope_timebase_ns(unsigned i) { return timebase_ns(i); }

void scope_channel(int ch, struct scope_channel *c) {
    const struct chan *s = chan_of(ch);
    c->on = s->on;
    c->range = s->range;
    c->pos = s->pos;
    c->probe = s->probe;
    c->input = s->input;
    c->bwl = s->bwl;
    c->rec_range = scope_priv_rec_range(s);
}

bool scope_set_input(int ch, enum scope_input in) {
    if ((ch != 1 && ch != 2) || in > SCOPE_IN_GND) return false;
    chan_of(ch)->input = (uint8_t)in;
    wr(0x29, input_reg());
    return true;
}

// Reg 2E is never written by stock; its power-on value is no limit. Bit 0 limits CH1 (measured), bit 1 CH2 (assumed)
bool scope_set_bwl(int ch, bool on) {
    if (ch != 1 && ch != 2) return false;
    chan_of(ch)->bwl = on;
    wr(0x2E, (uint16_t)(ch1.bwl | ch2.bwl << 1));
    return true;
}

unsigned scope_timebase_applied(void) { return tb_applied; }
double scope_timebase_rate_hz(unsigned i) { return timebase_rate(i, !two()); }
const char *scope_timebase_name_of(unsigned i) { return timebase_name(i); }

const char *scope_state_name(enum scope_state s) {
    static const char *const names[] = {"STOP", "AUTO", "TRIG", "READY"};
    return names[s];
}

const volatile uint32_t *scope_trace(uint32_t *count) {
    *count = trace_n;
    return trace;
}

// The trigger's record sample: post before the end, less the trigger path's 28 ns (45 at 250 MS/s), plus the fine
// delay 24 taken as 8 bits (-6 puts it 250 samples on; Tools-Bench tbcheck.py, 2026-12-02)
static double record_trigger(const struct acq *a, double rate_hz) {
    double latency_s = a->mul == 2 ? 45e-9 : 28e-9;
    return (double)a->len - (double)a->post - latency_s * rate_hz + (double)(uint8_t)a->comp;
}

void scope_window(struct scope_window *w) {
    struct acq a;
    acq_of(tb_applied, 0, &a);
    if (pan.on) a.start = (uint32_t)pan.start;
    // Readout column 0 in the deep record: 1C + 22 + 7 columns - 5, exact from 200 ns to 50 ms/div with 1E = 2-25
    // (Tools-Bench deepcheck.py window, 2026-11-30); 100 ns (one value a column) is 1C + 22 + 4, exact on the scope
    // (2026-11-30); 50 ns and faster (interpolated) unchecked
    w->start = (int32_t)a.start + a.shift + (a.step == 1 && a.interp == 1 ? 4 : 7 * (int32_t)a.step - 5);
    w->step = a.step;
    w->columns = 300;
    w->rate_hz = timebase_rate(tb_applied, !two());  // nominal: stock's slow dividers are one below
    w->len = a.len;
    w->roll = a.roll != 0;
    w->shift = a.shift;
    struct acq c;  // the capture's own: stopped, the offset it ran at, not the pan's
    acq_of(tb_applied, !running && cap.valid ? cap.h : h_win, &c);
    w->trig = record_trigger(&c, w->rate_hz);
    w->pre = c.pre;
    w->post = c.post;
    w->comp = (int16_t)c.comp;
}

// Stock: 0x11 when stopped or waiting for a trigger (0804165E, 0803F052)
bool scope_redraw_needed(void) { return !running || paused || info.state == SCOPE_READY; }

// The writes of a Stop and a Run (2D, then a full setup), without either: the screen and the status still read running.
// rec_range is the range the record was taken at, as at a Stop (scope_deep_restore's gain stays 1).
bool scope_pause(bool on) {
    if (on) {
        if (!running || paused) return false;
        wr(0x2D, 1);
        ch1.rec_range = ch1.range;
        ch2.rec_range = ch2.range;
        paused = true;
        return true;
    }
    if (!paused) return false;
    paused = false;
    if (running) {
        wr(0x2D, 0);
        setup_current();
    }
    return true;
}

bool scope_paused(void) { return paused; }

// Stock resumes a running acquisition with a full setup (08023FA6). Stopped, it leaves the deep window;
// we rewrite the screen's as its stopped redraw 0804132C(1) does, so readouts and display match again.
void scope_deep_restore(void) {
    if (running && !paused) {
        setup_current();
        return;
    }
    struct acq a;
    acq_of(tb_applied, h_win, &a);
    wr(0x03, layers);
    wr32(0x22, (uint32_t)a.shift);
    wr32(0x1C, pan.on ? (uint32_t)pan.start : a.start);
    wr32(0x1E, a.step);
    wr32(0x20, a.count);
    wr(0x25, a.interp);
    wr(0x24, a.comp);
    wr(0x27, chan_mask());
    wr(0x60, pan.on ? pan.first : 0);
    wr(0x61, pan.on ? pan.last : 0x12B);
    for (int k = 0; k < 2; k++) {  // stock's 08023090: drawn = (sample - pos) x gain + pos, pos as at the stop
        const struct chan *c = k ? &ch2 : &ch1;
        uint32_t g = ((uint32_t)ranges[c->rec_range].mv << 10) / ranges[c->range].mv;
        wr((uint8_t)(0x6C + k), (uint16_t)(g > 0xFFFFU ? 0xFFFFU : g));
        wr((uint8_t)(0x6E + k), (uint16_t)c->pos);
        wr((uint8_t)(0x70 + k), (uint16_t)-c->pos);
    }
    wr(0x11, 1);
}

uint8_t scope_priv_rec_range(const struct chan *c) { return running ? c->range : c->rec_range; }

// ---- horizontal position: the interface ----

int32_t scope_hoff(void) { return roll_now() ? roll_h : hoff; }
int32_t scope_hoff_setting(void) { return hoff; }
bool scope_hoff_rolling(void) { return roll_now(); }
int32_t scope_hoff_shown(void) { return h_win; }
bool scope_hoff_pending(void) { return !roll_now() && !running && hoff != h_win; }

bool scope_set_hoff(int32_t h) {
    int32_t lo, hi;
    if (roll_now()) {  // stock: keys do nothing and a SCPI value is only kept until the roll ends, within the limits
        hoff_limits(&lo, &hi);
        roll_h = h < lo ? lo : h > hi ? hi : h;
        return h >= lo && h <= hi;
    }
    hoff_limits(&lo, &hi);
    hoff = h < lo ? lo : h > hi ? hi : h;
    hoff_ps = ps_of(hoff, tb);
    hoff_commit();
    log_printf("horizontal position %ld columns (%ld requested), 15/17 for %s", (long)hoff, (long)h,
               timebase_name(tb));
    return h >= lo && h <= hi;
}

// The saved setting comes back whatever the screen is doing now; the clamp is the running one
void scope_hoff_restore(int32_t h) {
    int32_t lo, hi;
    timebase_hlimits(tb, !two(), TIMEBASE_DEPTH, &lo, &hi);
    hoff = h < lo ? lo : h > hi ? hi : h;
    hoff_ps = ps_of(hoff, tb);
    if (running) setup_current();
}

bool scope_hoff_step(int32_t columns) {
    if (roll_now()) return false;
    int32_t before = hoff;
    scope_set_hoff((int32_t)hclamp((int64_t)hoff + columns));
    return hoff != before;
}

// ---- for scope_meas.c (scope_priv.h) ----

const struct chan *scope_priv_chan(int ch) { return chan_of(ch); }
bool scope_priv_running(void) { return running; }
bool scope_priv_two(void) { return two(); }
unsigned scope_priv_tb(void) { return tb_applied; }
void scope_priv_acq(struct acq *a) { acq_of(tb_applied, 0, a); }
uint16_t scope_priv_range_mv(int r) { return ranges[r].mv; }
struct scope_info *scope_priv_info(void) { return &info; }
void scope_priv_wait_ms(uint32_t ms) { wait_ms(ms); }
uint32_t scope_priv_rd32(uint8_t reg) { return rd32(reg); }
