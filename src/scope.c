// The scope's policy, any gateware: settings, ranges, timebases, trigger levels, run, stop, Single, the horizontal
// position, the front end's values from the calibration record. Registers are the backend's (scope_hw.h).
#include "scope.h"

#include "board.h"
#include "cal.h"
#include "hot.h"
#include "ilv.h"
#include "log.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "timebase.h"
#include "vdiv.h"

#include <string.h>

static uint16_t rec16(uint32_t off) { return (uint16_t)(CAL_REC[off] | CAL_REC[off + 1] << 8); }
static int16_t rec_s16(uint32_t off) { return (int16_t)rec16(off); }

// Record offsets (fpga-registers.md, "Calibration record"); 2 bytes per range, range 0 = 10 mV ... 9 = 10 V
#define REC_TRIM_CH1 0x282U   // reg 0x59, used as stored
#define REC_TRIM_CH2 0x2A2U   // reg 0x5A with both channels on
#define REC_POS_A_CH1 0x202U  // position DAC at -3 div (pos -75 counts); 0x242: at +3 div
#define REC_POS_B_CH1 0x242U
#define REC_POS_A_CH2 0x222U
#define REC_POS_B_CH2 0x262U
#define REC_IL_A 0x4B0U  // interleave offset (reg 0xB3 with CH1 alone) at pos -75 and +75
#define REC_IL_B 0x4B8U
#define REC_D0 0x1EAU

#define ATT_FROM 5  // 500 mV and up have the attenuator bit in reg 0x2A set (stock's table 0804705C, byte 0)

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

#define TB_COUNT TIMEBASE_COUNT
#define TB_BOOT TIMEBASE_BOOT

// Stock's saved settings on this unit: CH1 1 V DC, trigger 480 mV rising auto (AC level 0); CH2 off at 100 mV, -2 div
// (the probes are ours: 10X)
struct scope_core sc = {
    .ch1 = {6, 0, 480000, true, SCOPE_PROBE_DEFAULT, 0, SCOPE_IN_DC, false, 6, 0, 0, 0, 1000000, 1000000},
    .ch2 = {3, SCOPE_POS_DEFAULT(2), 0, false, SCOPE_PROBE_DEFAULT, 0, SCOPE_IN_DC, false, 3, 0, 0, SCOPE_POS_DEFAULT(2), 100000, 100000},
    .trig = {.source = 1, .sweep = SCOPE_SWEEP_AUTO, .nth = SCOPE_TRIG_NTH_DEFAULT, .low_ns = SCOPE_TRIG_LOW_NS,
             .up_ns = SCOPE_TRIG_UP_NS, .ser = {.event = SCOPE_SE_DATA, .idle_us = SCOPE_SER_IDLE_US},
             .sda = 1},
    .tb = TB_BOOT,
    .tb_applied = TB_BOOT,
};

static struct ilv_cal ilv;  // the unit's trims (ilv.h): zero = stock's registers
static uint8_t unit_tag[3];  // names this unit, from its calibration record: trims made on another are refused

// Horizontal position (docs/re/horizontal-position.md): h in display columns, 25 per division,
// positive = trigger left of centre; the time is kept so a timebase change keeps the trigger where it was
#define ROLL_H 50  // what stock forces while rolling
static enum scope_roll roll_mode = SCOPE_ROLL_AUTO;

// Timebase > Mode: Auto rolls from 100 ms/div as stock, Roll from 20 ms/div, Normal never (seen on the scope); a kind
// other than Edge takes triggered records, as OpenOSC's (provisional, 2026-12-19: chosen for the owner, to confirm)
static bool seg_on;  // segments: each needs its trigger, as the other kinds
static bool rolls(unsigned t) {
    if (sc.trig.kind != SCOPE_TK_EDGE || seg_on) return false;
    if (roll_mode == SCOPE_ROLL_AUTO) return timebase_roll(t);
    return roll_mode == SCOPE_ROLL_ON && timebase_forced_roll(t);
}
static enum scope_acq acq;
static int32_t hoff, roll_h;  // setting at tb; the value shown while rolling
static int64_t hoff_ps;  // the trigger time from the reference's column
static int32_t tref_col;  // scope_tref's column, as hoff: +-SCOPE_TREF_COLUMNS or 0
static bool roll_on;
static bool roll_restart;  // a V/div change while rolling: restart at roll_restart_at, as stock (080236B0)
static uint32_t roll_restart_at;

// ---- the front end's values (scope_priv.h) ----

static uint16_t trim(uint8_t range) { return sc.cal.ok ? rec16(REC_TRIM_CH1 + 2U * range) : fb_trim[range]; }
static uint16_t trim_ch2(uint8_t range) { return sc.cal.ok ? rec16(REC_TRIM_CH2 + 2U * range) : fb_trim_ch2[range]; }

static const struct ilv_trim *ilv_now(void) { return &ilv.r[sc.ch1.range < ILV_RANGES ? sc.ch1.range : ILV_RANGES - 1]; }
// Reg D0 as stock's: the record's phase byte, signed and kept within +-64 (the factory menu's limit), plus the trim
static uint16_t d0_value(void) {
    if (!ilv.d0) return sc.cal.d0;  // as stock wrote it, whatever the byte
    int v = (int8_t)sc.cal.d0 + ilv.d0;
    return (uint8_t)(v > 64 ? 64 : v < -64 ? -64 : v);
}

// Linear between the record's DAC values at -75 and +75 counts; truncation as stock (matches every logged value).
// The unit's zero trim (Self calibration) is added last: zero = stock's value.
static uint16_t pos_dac(int ch, const struct chan *c) {
    int32_t zero = ilv.r[c->range < ILV_RANGES ? c->range : ILV_RANGES - 1].zero[ch - 1];
    if (!sc.cal.ok) return (uint16_t)((ch == 1 ? fb_pos_ch1[c->range] : FB_POS_CH2) + zero);
    int32_t a = rec16((ch == 1 ? REC_POS_A_CH1 : REC_POS_A_CH2) + 2U * c->range);
    int32_t b = rec16((ch == 1 ? REC_POS_B_CH1 : REC_POS_B_CH2) + 2U * c->range);
    return (uint16_t)(a + (c->pos + 3 * COUNTS_PER_DIV) * (b - a) / (6 * COUNTS_PER_DIV) + zero);
}

// Position DAC units per count of the channel's range (the record's two points; this unit's values when it is
// implausible): how far a zero trim moves the trace
static const float fb_dac_per_count[RANGE_COUNT] = {1.86f, 3.71f, 9.28f, 18.45f, 36.67f, 1.87f, 3.71f, 7.44f, 18.55f, 37.61f};
float scope_dac_per_count(int ch, int range) {
    if (range < 0 || range >= RANGE_COUNT) return 0;
    if (!sc.cal.ok) return fb_dac_per_count[range];
    int32_t a = rec16((ch == 1 ? REC_POS_A_CH1 : REC_POS_A_CH2) + 2U * (unsigned)range);
    int32_t b = rec16((ch == 1 ? REC_POS_B_CH1 : REC_POS_B_CH2) + 2U * (unsigned)range);
    return (float)(a - b) / (6 * COUNTS_PER_DIV);
}

uint16_t scope_fe_trim(uint8_t range) { return trim(range); }
uint16_t scope_fe_trim_b(void) {
    uint16_t t = trim(sc.ch1.range);
    return scope_two() ? trim_ch2(sc.ch2.range) : (uint16_t)(t + sc.cal.trim_half + ilv_now()->d5a);
}
uint16_t scope_fe_pos_dac(int ch) { return pos_dac(ch, scope_chan(ch)); }
uint16_t scope_fe_d0(void) { return d0_value(); }

// Reg 29, 2 bits a channel (CH1 low): 1 DC, 0 AC, 2 GND. With CH2 off both fields carry CH1's, as stock (08012714):
// at 250 MS/s both ADC halves sample CH1 (review 2026-12-01)
uint16_t scope_fe_input(void) {
    static const uint8_t code[3] = {1, 0, 2};
    return (uint16_t)(code[sc.ch1.input] | code[scope_two() ? sc.ch2.input : sc.ch1.input] << 2);
}

uint16_t scope_fe_gain(bool with_ch2) {
    return (uint16_t)(ranges[sc.ch1.range].gain | (with_ch2 ? ranges[sc.ch2.range].gain << 3 : 0));
}

uint16_t scope_fe_att(void) {
    return (uint16_t)((sc.ch1.range >= ATT_FROM ? 1U : 0U) | (sc.ch2.range >= ATT_FROM ? 2U : 0U));
}

// CH1 alone: the interleave offset at CH1's position, clip limits symmetric around it. Two channels: no interleave,
// full clip range (stock's CH2 on, sweep-channel.txt).
void scope_fe_interleave(int32_t *off_out, int32_t *clip) {
    int32_t off = 0, m = 0x7F;
    if (!scope_two()) {
        int32_t p = sc.ch1.pos + 3 * COUNTS_PER_DIV;
        if (p < 0) p = -p;
        off = sc.cal.il_a + (p * (sc.cal.il_b - sc.cal.il_a) / 2) / (3 * COUNTS_PER_DIV) + ilv_now()->db3;
        int32_t hi = 127 - off > 127 ? 127 : 127 - off;
        int32_t lo = -127 - off < -127 ? -127 : -127 - off;
        m = hi < -lo ? hi : -lo;
    }
    *off_out = off;
    *clip = m;
}

// ---- setups ----

void (*scope_fe_bench)(unsigned what);

static void bench(unsigned what) {
    if (scope_fe_bench) scope_fe_bench(what);
}

static bool single_done;  // stopped by a Single's completion, nothing run since

// Every start or stop of the backend: it ends a Stop that waits for the capture under way
static void hw_run(bool run) {
    sc.info.stopping = false;
    if (run) single_done = false;
    scope_hw->run(run);
}

static unsigned pos_bit(int ch) { return ch == 1 ? SCOPE_FE_POS1 : ch == 2 ? SCOPE_FE_POS2 : 0U; }

// A full setup: the offset in 15/17 (and 24 at interpolated timebases); rolling, stock keeps the last ones
// (here those of h = 0). It ends any stopped pan and capture.
void scope_priv_setup(uint16_t lay) {
    sc.h_win = rolls(sc.tb) ? 0 : hoff;
    sc.layers = lay;
    scope_hw->capture();
    bench(SCOPE_FE_SETUP);
    sc.tb_applied = sc.tb;
    sc.cap.valid = false;
    sc.pan.on = false;
    sc.info.setup_ms = board_millis();
}

// Trace layer off while Single waits for its capture, as stock (080413AE); on otherwise. Under a pause (a key while a
// host reads the held record) it ends the pause, as scope_pause(false) does: the record is gone
static void setup_current(void) {
    if (sc.paused) {
        sc.paused = false;
        if (!sc.paused_on) hw_run(true);
    }
    scope_priv_setup(sc.trig.sweep == SCOPE_SWEEP_SINGLE ? 1 : 3);
}

// ---- horizontal position ----

static bool roll_now(void) {
    bool r = sc.running && rolls(sc.tb);
    if (r && !roll_on) roll_h = ROLL_H;
    roll_on = r;
    return r;
}

SLOW static void rec_note(void) {
    for (int ch = 1; ch <= 2; ch++) {
        struct chan *c = scope_chan(ch);
        c->rec_range = c->range;
        c->rec_uv = c->uv;
        c->rec_pos = c->pos;
    }
}

// What the stopped record was taken with, for the pan
static void capture_note(void) {
    sc.info.stops++;
    rec_note();
    sc.cap.valid = true;
    sc.cap.one = !scope_two();
    sc.cap.tb = sc.tb_applied;
    if (scope_hw->shown) scope_hw->shown(&sc.cap.tb, &sc.cap.one);  // an older setup's: no pan (pannable)
    if (scope_hw->zooms) sc.h_win = hoff;  // a roll ran at 0: from here its screen is the setting's
    sc.cap.h = sc.h_win;
    sc.pan.on = false;
}

bool scope_can_zoom(void) { return scope_hw->zooms && !sc.running && sc.cap.valid && scope_has_record(); }

// Stopped, stock's record can be panned at the timebase it was taken with when a column is a whole sample or more
static bool pannable(void) {
    if (scope_hw->zooms) return scope_can_zoom() && scope_hw->zooms(sc.tb);
    return !sc.running && sc.cap.valid && sc.cap.tb == sc.tb && sc.tb_applied == sc.tb && sc.cap.one == !scope_two() &&
           !rolls(sc.tb) && !timebase_interp(sc.tb, sc.cap.one);
}

static void run_limits(int32_t *lo, int32_t *hi) {
    if (scope_hw->hlimits) scope_hw->hlimits(false, 0, lo, hi);
    else timebase_hlimits(sc.tb, !scope_two(), scope_hw->depth(), lo, hi);
}

static void hoff_limits(int32_t *lo, int32_t *hi) {
    if (!pannable()) {
        run_limits(lo, hi);
    } else if (scope_hw->hlimits) {
        scope_hw->hlimits(true, sc.cap.h, lo, hi);
    } else {
        struct timebase_pan p;
        timebase_pan(sc.tb, sc.cap.one, scope_hw->depth(), sc.cap.h, hoff, &p);
        *lo = p.lo;
        *hi = p.hi;
    }
}

static int32_t hclamp(int64_t h) {
    int32_t lo, hi;
    hoff_limits(&lo, &hi);
    return h < lo ? lo : h > hi ? hi : (int32_t)h;
}

// The setting's limits: with a stopped record of ours also what a run reaches, so a host can set up the next capture
// (the screen stays on the record, pan_apply, and the rest waits for Run)
static void set_limits(int32_t *lo, int32_t *hi) {
    hoff_limits(lo, hi);
    if (!scope_hw->zooms || !pannable()) return;
    int32_t a, b;
    run_limits(&a, &b);
    if (a < *lo) *lo = a;
    if (b > *hi) *hi = b;
}

static int64_t ps_of(int32_t h, unsigned t) {  // saturating: a large H at slow timebases passes 2^63
    int64_t col = (int64_t)timebase_col_ps(t);
    if (h > INT64_MAX / col) return INT64_MAX;
    if (h < -(INT64_MAX / col)) return -INT64_MAX;
    return h * col;
}

// After a timebase or channel change: the same trigger time in the new columns (truncated, as stock), clamped
// to the new limits; the time itself stays, so going back restores the column count
static void hoff_recompute(void) {
    int32_t lo, hi;
    int64_t h = hoff_ps / (int64_t)timebase_col_ps(sc.tb) + tref_col;
    set_limits(&lo, &hi);
    hoff = h < lo ? lo : h > hi ? hi : (int32_t)h;
}

static void pan_apply(void) {
    if (!scope_hw->zooms) {
        struct timebase_pan p;
        timebase_pan(sc.tb, sc.cap.one, scope_hw->depth(), sc.cap.h, hoff, &p);
        sc.pan.on = true;
        sc.pan.start = p.start;
        sc.pan.first = p.first;
        sc.pan.last = p.last;
    }
    sc.h_win = hclamp(hoff);
    scope_deep_restore();  // the window over the stored record, then 11 = 1
}

// Running: a full setup. Stopped: the pan, where there is one; else it waits for Run.
static void hoff_commit(void) {
    if (sc.running) {
        setup_current();
    } else if (pannable()) {
        pan_apply();
    } else if (scope_can_zoom()) {
        scope_deep_restore();  // not drawn at the timebase set: as it was taken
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

SLOW void scope_init(void) {
    scope_hw_choose();
    compute_unit_tag();
    unsigned bad = cal_check(CAL_REC);
    sc.cal.ok = !(bad & CAL_BAD_FRONT);
    sc.cal.tdelay_ok = !(bad & CAL_BAD_TDELAY);
    sc.cal.trim_half = !sc.cal.ok ? FB_TRIM_HALF : cal_half_trim(CAL_REC);
    sc.cal.il_a = sc.cal.ok ? rec_s16(REC_IL_A) : FB_IL;
    sc.cal.il_b = sc.cal.ok ? rec_s16(REC_IL_B) : FB_IL;
    sc.cal.d0 = sc.cal.ok ? CAL_REC[REC_D0] : FB_D0;
    sc.info.fallbacks = (sc.cal.tdelay_ok ? 0U : SCOPE_FB_SHIFT) | (sc.cal.ok ? 0U : SCOPE_FB_RECORD);
    if (bad) {
        log_printf("cal record 0x%08lX: check %X, FALLBACK to stock's values on this unit for those parts",
                   (unsigned long)boardmap()->rec, bad);
    } else {
        log_printf("cal record 0x%08lX plausible: values from it", (unsigned long)boardmap()->rec);
    }
    scope_hw->init();  // stock's boot order, its two full setups included; it leaves the trace layer on
    sc.layers = 3;
    sc.running = true;
    sc.info.running = true;
}

enum scope_fpga_state scope_fpga(void) { return scope_hw->fpga ? scope_hw->fpga() : SCOPE_FPGA_OK; }

SLOW void scope_down(void) {
    if (scope_hw->down) scope_hw->down();
}

// The boot's setup with the settings as they are; a Single goes on waiting, a stopped scope has no record to show
SLOW void scope_restore(void) {
    bool runs = sc.running && !sc.info.stopping;
    sc.paused = false;
    sc.info.stopping = false;
    scope_hw->init();
    if (acq == SCOPE_ACQ_AVG && !scope_can_average()) scope_set_acq(SCOPE_ACQ_SAMPLE);  // an older image loaded
    if (!scope_can_segments()) seg_on = false;
    scope_hw->settled();
    if (!runs) {
        hw_run(false);
        sc.running = sc.info.running = false;
        sc.info.state = SCOPE_STOP;
    } else if (sc.trig.sweep == SCOPE_SWEEP_SINGLE) {
        setup_current();
    }
}

void scope_relay_poll(void) { scope_hw->relay_poll(); }
void scope_relay_release(void) { scope_hw->relay_release(); }

// Stock's 08021584: Auto shows TRIG or AUTo; Normal TRIG or READy, trace layer on at the first trigger;
// Single READy until the FPGA stops (0x3E = 1, likely), then STOP with the captured trace shown.
void scope_poll(void) {
    scope_relay_poll();
    if (roll_restart && !sc.paused && (int32_t)(board_millis() - roll_restart_at) >= 0) {
        roll_restart = false;
        if (roll_now()) setup_current();  // the old samples were taken at the old V/div
    }
    struct scope_hw_status st;
    bench(SCOPE_FE_POLL);
    scope_hw->poll(&st);
    sc.info.r3e = st.r3e;
    sc.info.r3c = st.r3c;
    sc.info.max = st.max;
    sc.info.min = st.min;
    sc.info.polls++;
    if (st.triggered) sc.info.trig_polls++;
    if (sc.paused) {
        // 3E reads stopped while paused: the state stays what it was
    } else if (!sc.running || st.stopped) {
        if (sc.running && (sc.trig.sweep == SCOPE_SWEEP_SINGLE || sc.info.stopping)) {
            bool single = sc.trig.sweep == SCOPE_SWEEP_SINGLE;  // a Stop waited for it: still the Single's record
            sc.running = false;
            sc.info.running = false;
            sc.info.stopping = false;
            sc.layers = 3;
            scope_hw->layers();
            capture_note();
            if (single) {
                single_done = true;
                sc.info.singles++;
                log_printf("single capture done (3E=1, 3C=%04X)", st.r3c);
            } else {
                log_printf("stopped: the capture the Stop waited for is the record");
            }
        }
        sc.info.state = SCOPE_STOP;
    } else if (sc.info.stopping) {
        sc.info.state = SCOPE_READY;  // shown as a Single armed is: the record still to come
    } else if (sc.trig.sweep == SCOPE_SWEEP_AUTO && !seg_on) {
        sc.info.state = st.triggered ? SCOPE_TRIG : SCOPE_AUTO;
    } else if (st.triggered && (sc.trig.sweep != SCOPE_SWEEP_SINGLE || acq == SCOPE_ACQ_AVG || seg_on)) {  // or it fills
        if (sc.layers != 3) {
            sc.layers = 3;
            scope_hw->layers();
        }
        sc.info.state = SCOPE_TRIG;
    } else {
        sc.info.state = SCOPE_READY;
    }
    if (sc.info.polls <= 4) {
        log_printf("poll %lu: 3E=%04X 3C=%04X 62=%04X 63=%04X", sc.info.polls, st.r3e, st.r3c, (uint16_t)sc.info.max,
                   (uint16_t)sc.info.min);
    }
}

// One frame without a trigger; Single then completes (scope_poll stops). Stock writes nothing while stopped.
SLOW bool scope_force_trigger(void) {
    if (!sc.running) return false;
    if (sc.paused) scope_pause(false);  // a host's hold: nothing under way to force
    scope_hw->force();
    sc.info.forces++;
    return true;
}

// Ours: a Single's record, a running one's and a stopped one's reach differently far (the time itself stays, hoff_ps)
static void hoff_run(void) {
    if (!scope_hw->hlimits) return;
    int32_t lo, hi;
    run_limits(&lo, &hi);
    hoff = hoff < lo ? lo : hoff > hi ? hi : hoff;
}

static void run_now(bool run) {
    sc.paused = false;
    if (run && sc.trig.sweep_hw != sc.trig.sweep) {
        sc.trig.sweep_hw = sc.trig.sweep;
        scope_hw->trigger();
    }
    hw_run(run);
    if (run) {
        sc.running = true;  // before the setup: its view is of records to come, at the V/div and position set
        hoff_run();
        setup_current();
    } else if (sc.running) {
        capture_note();
    }
    sc.running = run;
    sc.info.running = run;
    log_printf("%s at %s", run ? "run" : "stop", timebase_name(sc.tb_applied));
}

// A Stop always waits for the capture under way, also one waiting for its trigger; a second Stop drops it (review of
// 5bedc87a; owner, 2026-12-19)
void scope_run(bool run) {
    bool wait = !run && sc.running && !sc.paused && !sc.info.stopping && scope_hw->stop_soon;
    if (wait && scope_hw->stop_soon()) {
        sc.info.stopping = true;
        log_printf("stop: waiting for the capture under way (a second Stop drops it)");
        return;
    }
    if (!run && sc.info.stopping) log_printf("stop at once: the capture under way is dropped");
    run_now(run);
}

void scope_stop_now(void) { run_now(false); }

// Back from another screen: both front ends, the trigger and its levels as set, then the acquisition running
// (stock's 0801050C(0) on :MODe OSC) or, stopped, the screen's window over the record kept
void scope_resume(bool run) {
    bench(SCOPE_FE_POS1 | SCOPE_FE_POS2);
    scope_hw->channel(1);
    scope_hw->channel(2);
    if (run) sc.trig.sweep_hw = sc.trig.sweep;
    scope_hw->trigger();
    scope_hw->levels(1);
    scope_hw->levels(2);
    sc.running = run;
    sc.info.running = run;
    sc.paused = false;
    hw_run(run);
    if (run) {
        hoff_run();
        setup_current();
    } else {
        scope_deep_restore();  // stopped: the window only, as its stopped branch
    }
    log_printf("scope resumed (%s) at %s", run ? "run" : "stop", timebase_name(sc.tb_applied));
}

SLOW static void set_vdiv(int ch, uint8_t r, uint32_t uv) {
    struct chan *c = scope_chan(ch);
    bool same = r == c->range && uv != c->uv;  // the samples stay as they are: no write to the front end, no restart
    c->range = r;
    c->uv = uv;
    if (!same) {
        bench(pos_bit(ch));
        scope_hw->channel(ch);
    }
    if (!sc.running) {
        scope_deep_restore();  // the stored record redrawn at the new V/div (stock's 0804132C(1))
    } else if (same) {
        scope_hw->rescale();
    } else if (roll_now()) {
        roll_restart = true;
        roll_restart_at = board_millis() + 300U;
    }
    log_printf("CH%d %s (%s): 59=%04X 58=%04X 5%d=%04X", ch, vdiv_name(uv), ranges[r].name, trim(sc.ch1.range),
               scope_fe_gain(true), ch == 1 ? 0 : 1, pos_dac(ch, c));
}

SLOW bool scope_set_range_ch(int ch, int r) {
    if (r < 0 || r >= RANGE_COUNT) {
        log_printf("CH%d V/div stays %s: no such range", ch, vdiv_name(scope_chan(ch)->uv));
        return false;
    }
    set_vdiv(ch, (uint8_t)r, ranges[r].mv * 1000U);
    return true;
}

static bool vdiv_vernier[2];

bool scope_vdiv_vernier(int ch) { return vdiv_vernier[ch == 2] && scope_can_fine(); }

SLOW bool scope_set_vdiv_vernier(int ch, bool on) {
    if (on && !scope_can_fine()) return false;
    vdiv_vernier[ch == 2] = on;
    uint32_t uv = scope_chan(ch)->uv;
    unsigned r = vdiv_nearest(uv);
    if (!on && vdiv_step_uv(r) != uv) scope_set_range_ch(ch, (int)r);
    return true;
}

SLOW bool scope_set_vdiv_uv(int ch, uint32_t uv) {
    unsigned r = vdiv_range(uv);
    if ((ch != 1 && ch != 2) || vdiv_round(uv) != uv || (vdiv_step_uv(r) != uv && !scope_can_fine())) return false;
    set_vdiv(ch, (uint8_t)r, uv);
    return true;
}

SLOW uint32_t scope_vdiv_next(int ch, bool up) {
    uint32_t uv = scope_chan(ch)->uv;
    if (scope_vdiv_vernier(ch)) return vdiv_fine_step(uv, up);
    unsigned r = vdiv_range(uv);  // the step at uv, or the one above a fine value set with the vernier off
    if (up) r += vdiv_step_uv(r) == uv && r + 1U < RANGE_COUNT;
    else r -= r > 0;
    return vdiv_step_uv(r);
}

bool scope_set_range(int r) { return scope_set_range_ch(1, r); }

// Stock's :CH2:DISPlay ON/OFF: front end for the new channel set, then a full setup
SLOW bool scope_set_display(int ch, bool on) {
    if (ch != 2) return on;  // CH1 stays on
    if (on == sc.ch2.on) return true;
    sc.ch2.on = on;
    bench(SCOPE_FE_POS2);
    scope_hw->ch2(on);
    if (!on && sc.trig.source == 2) {
        sc.trig.source = 1;
        scope_hw->trigger();
    }
    hoff_recompute();  // 125 MS/s with two channels: other limits
    if (sc.running) {
        setup_current();
    }
    log_printf("CH2 %s: 27=%u", on ? "on" : "off", scope_chan_mask());
    return true;
}

static uint32_t depth_set;  // 0: the backend's longest, the default (stock's 8000; ours the whole record memory)

static uint8_t avg_log2 = SCOPE_AVG_LOG2;

bool scope_can_average(void) { return scope_hw->can_average && scope_hw->can_average(); }
unsigned scope_averages(void) { return avg_log2; }

// A new mode takes effect only from a restarted acquisition (2026-12-01: 2B alone changed nothing): Stop, Run, setup
bool scope_set_acq(enum scope_acq m) {
    if (m > SCOPE_ACQ_AVG || (m == SCOPE_ACQ_HRES && !scope_hw->hires) || (m == SCOPE_ACQ_AVG && !scope_can_average()))
        return false;
    acq = m;
    if (m == SCOPE_ACQ_AVG && seg_on) {  // the last one chosen
        seg_on = false;
        scope_hw->seg->set(0);
        hoff_recompute();
    }
    scope_hw->peak(m == SCOPE_ACQ_PEAK);
    if (scope_hw->hires) scope_hw->hires(m == SCOPE_ACQ_HRES);
    if (scope_hw->average) scope_hw->average(m == SCOPE_ACQ_AVG, avg_log2);
    if (sc.info.stopping) {
        scope_stop_now();  // the waiting Stop's record isn't wanted in the old mode: stopped at once, not restarted
    } else if (sc.running) {
        sc.paused = false;
        hw_run(false);
        hw_run(true);
        setup_current();
    }
    return true;
}

// Averaging starts again with the new number; a finished Single and a stopped record stay as they are
SLOW bool scope_set_averages(unsigned log2n) {
    if (log2n < 1 || log2n > SCOPE_AVG_LOG2_MAX || !scope_can_average()) return false;
    if (log2n == avg_log2) return true;
    avg_log2 = (uint8_t)log2n;
    if (acq == SCOPE_ACQ_AVG) scope_set_acq(acq);
    log_printf("averages %u", 1U << log2n);
    return true;
}

enum scope_acq scope_acq(void) { return acq; }

// ---- segments ----

static const uint8_t seg_counts[SCOPE_SEGS] = {2, 5, 10, 25, 50, 100, 200};
static uint8_t seg_i = SCOPE_SEGS_DEFAULT;

bool scope_can_segments(void) { return scope_hw->seg && scope_hw->seg->can(); }
bool scope_segments_on(void) { return seg_on; }
unsigned scope_segments_value(unsigned i) { return i < SCOPE_SEGS ? seg_counts[i] : 0U; }
unsigned scope_segments(void) { return seg_i; }

SLOW static void seg_apply(void) {
    scope_hw->seg->set(seg_on ? seg_counts[seg_i] : 0U);
    hoff_recompute();  // another length, and a timebase that rolls doesn't
    scope_set_acq(acq);  // running, started again
    log_printf("segments %u", seg_on ? seg_counts[seg_i] : 0U);
}

SLOW bool scope_set_segments(bool on) {
    if (on && !scope_can_segments()) return false;
    if (on == seg_on) return true;
    if (on && acq == SCOPE_ACQ_AVG) scope_set_acq(SCOPE_ACQ_SAMPLE);
    seg_on = on;
    seg_apply();
    return true;
}

SLOW bool scope_set_segments_n(unsigned i) {
    if (i >= SCOPE_SEGS || !scope_can_segments()) return false;
    if (i == seg_i) return true;
    seg_i = (uint8_t)i;
    if (seg_on) seg_apply();
    return true;
}

SLOW void scope_segs(struct scope_segs *s) {
    *s = (struct scope_segs){0};
    if (scope_can_segments()) scope_hw->seg->state(s);
}

// Another record than the one shown before: counted as one (scope_info.stops), so it is measured, decoded and leased anew
SLOW bool scope_segment_show(unsigned i, bool all) {
    if (sc.running || !scope_can_segments() || !scope_hw->seg->show(i, all)) return false;
    sc.info.stops++;
    return true;
}

SLOW bool scope_segment_time(unsigned i, int64_t *t64) {
    int64_t first;
    if (sc.running || !scope_can_segments() || !scope_hw->seg->time(1, &first) || !scope_hw->seg->time(i, t64)) return false;
    *t64 -= first;
    return true;
}
bool scope_can_hires(void) { return scope_hw->hires != 0; }

static bool persist;
bool scope_can_persist(void) { return scope_hw->can_persist && scope_hw->can_persist(); }
bool scope_persist(void) { return persist; }
SLOW bool scope_set_persist(bool on) {
    if (on && !scope_can_persist()) return false;
    persist = on;
    if (scope_hw->persist) scope_hw->persist(on);
    return true;
}
static bool lines;  // Interpolation Linear
bool scope_can_sinc(void) { return scope_hw->can_sinc && scope_hw->can_sinc(); }
bool scope_sinc(void) { return !lines; }
SLOW bool scope_set_sinc(bool on) {
    if (!scope_can_sinc()) return false;
    lines = !on;
    scope_hw->sinc(on);
    return true;
}
static bool thin;
bool scope_can_thin(void) { return scope_hw->can_thin && scope_hw->can_thin(); }
bool scope_thin(void) { return thin; }
SLOW bool scope_set_thin(bool on) {
    if (!scope_can_thin()) return false;
    thin = on;
    scope_hw->thin(on);
    return true;
}
bool scope_can_clear(void) { return scope_hw->clear != 0; }
SLOW bool scope_clear_display(void) {
    if (!scope_hw->clear) return false;
    scope_hw->clear();
    return true;
}
void scope_set_peak(bool on) { scope_set_acq(on ? SCOPE_ACQ_PEAK : SCOPE_ACQ_SAMPLE); }
bool scope_peak(void) { return acq == SCOPE_ACQ_PEAK; }

// Record lengths a channel ACQ:MDEP takes: stock's 4K and 8K, then ours, the last the whole memory
static const uint32_t depths[SCOPE_DEPTHS] = {4000, TIMEBASE_DEPTH, 16384, 32768, 65536};

uint32_t scope_depth_value(unsigned i) { return i < SCOPE_DEPTHS ? depths[i] : 0; }
bool scope_can_depth(void) { return scope_hw->set_depth != 0; }
uint32_t scope_depth(void) { return depth_set ? depth_set : scope_hw->depth_max; }
uint32_t scope_depth_format(void) { return scope_hw->depth(); }
uint32_t scope_depth_max(void) { return scope_hw->depth_max; }
uint32_t scope_depth_whole(bool running) {
    return scope_hw->whole_depth ? scope_hw->whole_depth(running) : scope_hw->depth_max;
}

// Taken at the next capture, as a timebase change: the position clamped to the new limits, running a full setup
SLOW bool scope_set_depth(uint32_t values) {
    unsigned i = 0;
    while (i < SCOPE_DEPTHS && depths[i] != values) i++;
    if (i == SCOPE_DEPTHS || (!scope_hw->set_depth && values != TIMEBASE_DEPTH)) return false;
    if (values == scope_depth()) return true;
    depth_set = values == scope_hw->depth_max ? 0 : values;
    scope_hw->set_depth(values);
    hoff_recompute();
    if (sc.running) setup_current();
    log_printf("record length %lu", (unsigned long)values);
    return true;
}

SLOW bool scope_set_roll(enum scope_roll m) {
    if (m > SCOPE_ROLL_OFF) return false;
    roll_mode = m;
    hoff_recompute();
    hoff_commit();  // a full setup, as a timebase change
    log_printf("roll mode %d%s", (int)m, rolls(sc.tb) ? ", rolling" : "");
    return true;
}

enum scope_roll scope_roll_mode(void) { return roll_mode; }

bool scope_timebase_waits(void) { return scope_can_zoom() && !scope_hw->zooms(sc.tb); }

static bool vernier;
bool scope_can_fine(void) { return scope_hw->fine; }
bool scope_vernier(void) { return vernier && scope_can_fine(); }

SLOW bool scope_set_vernier(bool on) {
    if (on && !scope_can_fine()) return false;
    vernier = on;
    if (!on && timebase_is_fine(sc.tb)) scope_set_timebase(timebase_nearest(sc.tb));
    return true;
}

SLOW unsigned scope_timebase_next(bool up) {
    if (scope_vernier()) return timebase_fine_step(sc.tb, up);
    unsigned i = timebase_nearest(sc.tb);
    if (i != sc.tb) {  // a fine one from before the vernier went off: the step beyond it
        uint64_t at = timebase_ns(sc.tb), n = timebase_ns(i);
        if (up ? n > at : n < at) return i;
    }
    return up ? i + 1U < TB_COUNT ? i + 1U : i : i ? i - 1U : i;
}

bool scope_set_timebase(unsigned i) {
    if (!timebase_valid(i) || (timebase_is_fine(i) && !scope_can_fine())) return false;
    int64_t d = (int64_t)tref_col * ((int64_t)timebase_col_ps(sc.tb) - (int64_t)timebase_col_ps(i));
    if (scope_can_zoom() && __builtin_add_overflow(hoff_ps, d, &hoff_ps))  // a stopped zoom keeps the middle (owner)
        hoff_ps = d > 0 ? INT64_MAX : -INT64_MAX;
    sc.tb = i;
    hoff_recompute();
    hoff_commit();
    log_printf("timebase %s%s%s", timebase_name(sc.tb), rolls(sc.tb) ? ", roll" : "",
               sc.running ? "" : pannable() ? ", the stopped record" : ", applies at run");
    return true;
}

void scope_timebase_step(void) { scope_set_timebase((timebase_nearest(sc.tb) + 1) % TB_COUNT); }

// UART and I2C have no edge: the one set is kept for the next kind
static bool kind_has_either(unsigned k) { return k == SCOPE_TK_EDGE || k == SCOPE_TK_RUNT || scope_kind_bus(k); }

bool scope_can_either(void) { return scope_hw->trig_kinds && kind_has_either(sc.trig.kind); }

// Stock rewrites only 0x31 on an edge change; the thresholds move to the new edge's side here too
SLOW bool scope_set_edge(enum scope_edge e) {
    if (e > SCOPE_EDGE_EITHER || (e == SCOPE_EDGE_EITHER && !scope_can_either())) return false;
    sc.trig.edge = (uint8_t)e;
    scope_hw->trigger();
    scope_hw->levels(1);
    scope_hw->levels(2);
    log_printf("trigger edge %s", e == SCOPE_EDGE_EITHER ? "EITHER" : e == SCOPE_EDGE_FALL ? "FALL" : "RISE");
    return true;
}

bool scope_set_source(int ch) {
    if (ch != 1 && !(ch == 2 && sc.ch2.on)) return false;
    sc.trig.source = (uint8_t)ch;
    sc.trig.gen = false;
    scope_hw->trigger();
    log_printf("trigger source CH%d", ch);
    return true;
}

SLOW static bool kind_takes_gen(enum scope_trig_kind k) { return k == SCOPE_TK_EDGE || k == SCOPE_TK_NTH; }

SLOW bool scope_set_source_gen(void) {
    if (!scope_can_trgout() || !kind_takes_gen((enum scope_trig_kind)sc.trig.kind)) return false;
    sc.trig.gen = true;
    scope_hw->trigger();
    log_printf("trigger source: the generator");
    return true;
}

SLOW bool scope_can_trgout(void) { return scope_hw->trgout && scope_hw->trgout->can(); }
SLOW void scope_trgout(uint16_t mode, uint16_t width) {
    if (scope_can_trgout()) scope_hw->trgout->write(mode, width);
}

// Stock (sweep-trigger.txt): trigger word, 0x2D = 0, full setup
void scope_set_sweep(enum scope_sweep s) {
    sc.trig.sweep = sc.trig.sweep_hw = s;
    sc.paused = false;
    scope_hw->trigger();
    hw_run(true);
    sc.running = true;
    sc.info.running = true;
    hoff_run();
    setup_current();
    log_printf("trigger sweep %s", s == SCOPE_SWEEP_AUTO ? "AUTO" : s == SCOPE_SWEEP_NORMAL ? "NORMAL" : "SINGLE");
}

// The same chosen as a setting (key, menu, TRIG:SWE): stopped, the record shown is kept and Run takes it. Nothing is written
// meanwhile: after a finished Single 2D is still 0, and Owon's gateware might capture again on another sweep in 31
void scope_choose_sweep(enum scope_sweep s) {
    if (sc.running) {
        scope_set_sweep(s);
        return;
    }
    sc.trig.sweep = s;
    log_printf("trigger sweep %s, applies at run", s == SCOPE_SWEEP_AUTO ? "AUTO" : s == SCOPE_SWEEP_NORMAL ? "NORMAL" : "SINGLE");
}

// The Trigger menu's Sweep row (OpenOSC c4a3617f): after a finished Single, Auto or Normal starts capturing at once
SLOW void scope_menu_sweep(enum scope_sweep s) {
    if (single_done && s != SCOPE_SWEEP_SINGLE) scope_set_sweep(s);
    else scope_choose_sweep(s);
}

// A level of n counts at the channel's range, kept on the screen: a count is range / V/div rows, more than 1 at a fine one
static int level_clamp(const struct chan *c, int pos, int n) {
    int range_uv = ranges[c->range].mv * 1000;
    int lo = -(100 + pos) * (int)c->uv / range_uv, hi = (100 - pos) * (int)c->uv / range_uv;  // toward 0: within
    return n < lo ? lo : n > hi ? hi : n;
}

// Microvolts of n counts at a range (25 per division): exact, 400 uV a count at 10 mV/div
static int32_t counts_uv(int n, long vdiv_mv) { return (int32_t)((long long)n * vdiv_mv * 1000 / COUNTS_PER_DIV); }

// Kept to whole counts (stock: 250 mV at 200 mV/div reads back 248 mV, 3 mV at 10 mV/div 2.80 mV), the level
// within +-4 div on screen. At the probe tip, in microvolts.
void scope_set_trigger_uv(int64_t uv) {
    struct chan *c = scope_chan(sc.trig.source);
    long vdiv = ranges[c->range].mv;
    uv = uv > 50000000000LL ? 50000000000LL : uv < -50000000000LL ? -50000000000LL : uv;  // 50 kV: beyond 4 div at 10 kV/div
    int n = level_clamp(c, scope_level_pos(c), cal_trig_counts(uv, vdiv * c->probe));
    *scope_level_of(c) = counts_uv(n, vdiv);
    scope_hw->levels(sc.trig.source);
    log_printf("trigger level CH%d %ld uV at the BNC (%d counts, %s)", sc.trig.source, (long)*scope_level_of(c), n,
               scope_trig_ac() ? "AC" : "DC");
}

void scope_set_trigger_mv(int mv) { scope_set_trigger_uv((int64_t)mv * 1000); }

// Stock writes the source's levels only; both here, so a later source change finds the other one right
// (stock's 08041C6C: 0x2F and the levels)
SLOW bool scope_set_coupling(enum scope_trig_coupling c) {
    if (c > SCOPE_TC_LFREJ || (c == SCOPE_TC_LFREJ && !scope_hw->trig_kinds)) return false;
    sc.trig.coupling = (uint8_t)c;
    scope_hw->levels(1);
    scope_hw->levels(2);
    scope_hw->trigger();
    log_printf("trigger coupling %s", c == SCOPE_TC_LFREJ ? "LF reject" : c == SCOPE_TC_AC ? "AC" : "DC");
    return true;
}

// ---- our gateware's trigger kinds (docs/gateware-firmware.md "Trigger kinds"): each a setting the backend writes ----

bool scope_can_trig_kinds(void) { return scope_hw->trig_kinds; }

bool scope_trig_two_levels(void) {
    return sc.trig.kind == SCOPE_TK_RUNT || sc.trig.kind == SCOPE_TK_WINDOW || sc.trig.kind == SCOPE_TK_SLOPE;
}

bool scope_trig_kind_timed(enum scope_trig_kind k) { return k == SCOPE_TK_PULSE || k == SCOPE_TK_SLOPE; }

SLOW uint32_t scope_trig_step_ns(void) {
    if (scope_hw->trig_step_ns) return scope_hw->trig_step_ns();
    struct timebase_acq a;
    timebase_acq_roll(sc.tb, !scope_two(), rolls(sc.tb), &a);
    return a.mul == 2 ? 4U : 8U;  // the trigger compares every sample: 125 MS/s a lane, 250 interleaved
}

SLOW static void trig_changed(const char *what, long v) {
    scope_hw->trigger();
    log_printf("trigger %s %ld", what, v);
}

// Edge and the others at a timebase that rolls with Edge: a full setup, as a roll mode change
SLOW bool scope_set_trig_kind(enum scope_trig_kind k) {
    if ((unsigned)k >= SCOPE_TK_COUNT || (k != SCOPE_TK_EDGE && !scope_hw->trig_kinds)) return false;
    if ((k == SCOPE_TK_SERIAL && !scope_can_serial()) || (k == SCOPE_TK_I2C && !scope_can_i2c())) return false;
    if (sc.trig.gen && !kind_takes_gen(k)) return false;
    if (k == sc.trig.kind) return true;  // stock's Edge: nothing written
    bool rolled = rolls(sc.tb);
    sc.trig.kind = (uint8_t)k;
    if (sc.trig.edge == SCOPE_EDGE_EITHER && !kind_has_either(k)) sc.trig.edge = SCOPE_EDGE_RISE;
    if (rolls(sc.tb) == rolled) {
        trig_changed("kind", (long)k);
        return true;
    }
    hoff_recompute();
    hoff_commit();
    log_printf("trigger kind %d: %s", (int)k, rolled ? "triggered records, not roll" : "roll");
    return true;
}

SLOW bool scope_set_trig_when(enum scope_when w) {
    if ((unsigned)w >= SCOPE_WHENS || !scope_hw->trig_kinds) return false;
    sc.trig.when = (uint8_t)w;
    trig_changed("condition", (long)w);
    return true;
}

SLOW bool scope_set_trig_time(bool upper, uint32_t ns) {
    if (ns < SCOPE_TRIG_NS_MIN || ns > SCOPE_TRIG_NS_MAX || !scope_hw->trig_kinds) return false;
    *(upper ? &sc.trig.up_ns : &sc.trig.low_ns) = ns;
    trig_changed(upper ? "upper ns" : "lower ns", (long)ns);
    return true;
}

SLOW bool scope_set_holdoff(uint32_t ns) {
    if (ns > SCOPE_TRIG_NS_MAX || (ns && !scope_hw->trig_kinds)) return false;
    if (ns == sc.trig.hold_ns) return true;  // stock's 0: nothing written
    sc.trig.hold_ns = ns;
    trig_changed("holdoff ns", (long)ns);
    return true;
}

SLOW bool scope_set_nth(unsigned n) {
    if (n < 1 || n > SCOPE_TRIG_NTH_MAX || !scope_hw->trig_kinds) return false;
    sc.trig.nth = (uint16_t)n;
    trig_changed("nth", (long)n);
    return true;
}

SLOW bool scope_set_noise_reject(bool on) {
    if (on && !scope_hw->trig_kinds) return false;
    if (on == sc.trig.nrej) return true;  // stock's off: nothing written
    sc.trig.nrej = on;
    trig_changed("noise reject", on);
    return true;
}

#define LINE_SWING 5U  // counts: less is noise, not a line's two levels (as Auto Setup's MIN_PP_COUNTS)

SLOW bool scope_can_serial(void) { return scope_hw->can_serial && scope_hw->can_serial(); }
SLOW void scope_serial(struct scope_serial *s) { *s = sc.trig.ser; }

SLOW bool scope_set_serial(const struct scope_serial *s) {
    if (s->event >= SCOPE_SE_COUNT || s->qual >= SCOPE_SQ_COUNT || s->burst > SCOPE_SER_BURST_MAX || s->idle_us < 1U ||
        s->idle_us > SCOPE_SER_IDLE_US_MAX || !scope_can_serial())
        return false;
    struct scope_serial was = sc.trig.ser;
    was.ascii = s->ascii;  // the screen's: nothing to write
    sc.trig.ser = *s;
    if (sc.trig.kind == SCOPE_TK_SERIAL && memcmp(&was, s, sizeof was)) trig_changed("UART event", s->event);
    return true;
}

// Polled (sertrig.c): a format that stays as it was writes nothing
SLOW void scope_set_serial_line(const struct scope_serial_line *l) {
    struct scope_serial_line *n = &sc.trig.line;
    if (l->baud == n->baud && l->bits == n->bits && l->parity == n->parity && l->inverted == n->inverted) return;
    *n = *l;
    if (sc.trig.kind == SCOPE_TK_SERIAL) trig_changed("UART baud", (long)l->baud);
}

SLOW uint32_t scope_priv_bit_time(void) {
    uint32_t baud = sc.trig.line.baud;
    if (!baud) return 0;
    uint64_t t = (32000000000ULL + baud / 2U) / baud;  // 125 MHz x 256
    return t < 8U * 256U || t > UINT32_MAX ? 0U : (uint32_t)t;
}

SLOW enum scope_serial_state scope_serial_state(uint32_t *baud) {
    if (baud) *baud = sc.trig.line.baud;
    if (!sc.trig.line.baud) return SCOPE_SER_NO_BAUD;
    if (!scope_priv_bit_time()) return SCOPE_SER_FAST;
    return sc.trig.ser.event == SCOPE_SE_PARITY && !sc.trig.line.parity ? SCOPE_SER_NO_PARITY : SCOPE_SER_OK;
}

SLOW bool scope_can_i2c(void) { return scope_hw->can_i2c && scope_hw->can_i2c(); }
SLOW void scope_i2c(struct scope_i2c *s) { *s = sc.trig.i2c; }
SLOW int scope_i2c_sda(void) { return sc.trig.sda; }
SLOW bool scope_i2c_both(void) { return scope_two(); }

SLOW bool scope_set_i2c(const struct scope_i2c *s) {
    if (s->event >= SCOPE_IE_COUNT || s->dir >= SCOPE_ID_COUNT || s->ack >= SCOPE_IA_COUNT || s->qual >= SCOPE_SQ_COUNT ||
        ((s->addr | s->addr_mask) & 0x80U) || s->nth > SCOPE_I2C_BYTE_MAX || !scope_can_i2c())
        return false;
    bool same = !memcmp(&sc.trig.i2c, s, sizeof *s);
    sc.trig.i2c = *s;
    if (sc.trig.kind == SCOPE_TK_I2C && !same) trig_changed("I2C event", s->event);
    return true;
}

// Polled (sertrig.c), as UART's line
void scope_set_i2c_sda(int ch) {
    if (ch == sc.trig.sda || (ch != 1 && ch != 2)) return;
    sc.trig.sda = (uint8_t)ch;
    if (sc.trig.kind == SCOPE_TK_I2C) trig_changed("I2C SDA CH", ch);
}

SLOW bool scope_level_mid(int ch) {
    struct scope_meas m;
    scope_measure(ch, &m);
    if (!m.on || m.swing < LINE_SWING) return false;
    struct chan *c = scope_chan(ch);
    long vdiv = ranges[c->range].mv;
    int64_t uv = ((int64_t)m.max + m.min - 2 * m.pos) * m.mv * 1000 / (2 * COUNTS_PER_DIV);  // at the probe tip
    scope_level_dc_restore(ch, counts_uv(level_clamp(c, c->pos, cal_trig_counts(uv, vdiv * c->probe)), vdiv));
    return true;
}

SLOW bool scope_pick_i2c(void) {
    if (sc.trig.kind == SCOPE_TK_I2C) return true;
    if (!scope_two() || !scope_set_trig_kind(SCOPE_TK_I2C)) return false;
    scope_level_mid(1);
    scope_level_mid(2);
    return true;
}

// What a level setter keeps of uv (at the probe tip): whole counts of the source's V/div within +-4 div on screen
SLOW int64_t scope_trig_level_round(int64_t uv) {
    struct chan *c = scope_chan(sc.trig.source);
    long vdiv = ranges[c->range].mv;
    uv = uv > 50000000000LL ? 50000000000LL : uv < -50000000000LL ? -50000000000LL : uv;
    return (int64_t)counts_uv(level_clamp(c, scope_level_pos(c), cal_trig_counts(uv, vdiv * c->probe)), vdiv) * c->probe;
}

// As the first level: whole counts within +-4 div on screen, one per channel and coupling
SLOW bool scope_set_trigger2_uv(int64_t uv) {
    if (!scope_hw->trig_kinds) return false;
    struct chan *c = scope_chan(sc.trig.source);
    long vdiv = ranges[c->range].mv;
    uv = uv > 50000000000LL ? 50000000000LL : uv < -50000000000LL ? -50000000000LL : uv;
    int n = level_clamp(c, scope_level_pos(c), cal_trig_counts(uv, vdiv * c->probe));
    *scope_level2_of(c) = counts_uv(n, vdiv);
    scope_hw->levels(sc.trig.source);
    log_printf("trigger level 2 CH%d %ld uV at the BNC (%d counts)", sc.trig.source, (long)*scope_level2_of(c), n);
    return true;
}

SLOW bool scope_set_probe(int ch, int factor) {
    if ((ch != 1 && ch != 2) || (factor != 1 && factor != 10 && factor != 100 && factor != 1000)) return false;
    scope_chan(ch)->probe = (uint16_t)factor;
    log_printf("CH%d probe %dX", ch, factor);
    return true;
}

// Stock's position change (fpga-registers.md "Vertical"): 37/38, 29, 50 or 51 (with B2-B7), levels. The level
// keeps its volts unless the new position pushes it past +-4 div. The AC level ignores the position.
void scope_pos_restore(int ch, int counts) {
    struct chan *c = scope_chan(ch);
    if ((ch != 1 && ch != 2) || counts < -100 || counts > 100) return;
    c->pos = (int16_t)counts;
    long vdiv = ranges[c->range].mv;
    int n = cal_trig_counts(c->trig_uv, vdiv), m = level_clamp(c, c->pos, n);
    if (m != n) c->trig_uv = counts_uv(m, vdiv);
    n = cal_trig_counts(c->trig2_uv, vdiv), m = level_clamp(c, c->pos, n);
    if (m != n) c->trig2_uv = counts_uv(m, vdiv);
    bench(pos_bit(ch));
    scope_hw->position(ch);
    if (!sc.running) scope_deep_restore();  // the stored record at the new position
    log_printf("CH%d position %d counts: 5%d=%04X", ch, counts, ch == 1 ? 0 : 1, pos_dac(ch, c));
}

bool scope_set_pos(int ch, int counts) {
    if ((ch != 1 && ch != 2) || counts < -100 || counts > 100 || (!sc.running && !scope_can_zoom())) return false;
    scope_pos_restore(ch, counts);
    return true;
}

int32_t scope_level_dc_uv(int ch) { return (ch == 1 || ch == 2) ? scope_chan(ch)->trig_uv : 0; }

SLOW void scope_level_dc_restore(int ch, int32_t uv) {
    if (ch != 1 && ch != 2) return;
    struct chan *c = scope_chan(ch);
    if (c->trig_uv == uv) return;
    c->trig_uv = uv;
    if (!scope_trig_ac()) scope_hw->levels(ch);  // the AC level is what the registers carry in AC
}

int32_t scope_level2_dc_uv(int ch) { return (ch == 1 || ch == 2) ? scope_chan(ch)->trig2_uv : 0; }

SLOW void scope_level2_dc_restore(int ch, int32_t uv) {
    if (ch != 1 && ch != 2) return;
    struct chan *c = scope_chan(ch);
    if (c->trig2_uv == uv) return;
    c->trig2_uv = uv;
    if (!scope_trig_ac()) scope_hw->levels(ch);
}

const struct ilv_cal *scope_ilv(void) { return &ilv; }
bool scope_own_trims(void) { return scope_hw->own_trims; }

uint32_t scope_unit_tag(void) { return (uint32_t)unit_tag[0] | (uint32_t)unit_tag[1] << 8 | (uint32_t)unit_tag[2] << 16; }

// Trims carrying another unit's tag; untagged ones (set by hand before the tag existed) and all-zero ones pass
SLOW bool scope_ilv_foreign(const struct ilv_cal *c) {
    return !ilv_is_zero(c) && (c->unit[0] | c->unit[1] | c->unit[2]) && memcmp(c->unit, unit_tag, sizeof unit_tag) != 0;
}

// The trims go to the front end again for CH1's range (no relay, no attenuator), the ADC phase when it moved.
// A bad record is refused.
SLOW bool scope_set_ilv(const struct ilv_cal *c) {
    if (!ilv_valid(c) || scope_ilv_foreign(c) || (scope_hw->own_trims && c->d0)) return false;  // ours: no D0
    bool d0_moved = c->d0 != ilv.d0;
    bool zero_moved[2];
    for (int k = 0; k < 2; k++) {
        const struct chan *ch = scope_chan(k + 1);
        unsigned r = ch->range < ILV_RANGES ? ch->range : ILV_RANGES - 1;
        zero_moved[k] = c->r[r].zero[k] != ilv.r[r].zero[k];
    }
    ilv = *c;
    memcpy(ilv.unit, unit_tag, sizeof ilv.unit);  // trims in use are this unit's; none set, no tag
    if (ilv_is_zero(&ilv)) memset(ilv.unit, 0, sizeof ilv.unit);
    bench((zero_moved[0] ? SCOPE_FE_POS1 : 0U) | (zero_moved[1] ? SCOPE_FE_POS2 : 0U));
    scope_hw->trims(d0_moved, zero_moved[0], zero_moved[1]);
    log_printf("interleave trims: %s b3 %d 5a %d, d0 %d", ranges[sc.ch1.range].name, ilv_now()->db3, ilv_now()->d5a,
               ilv.d0);
    return true;
}

void scope_trigger(struct scope_trigger *t) {
    struct chan *c = scope_chan(sc.trig.source);
    t->source = sc.trig.source;
    t->edge = (enum scope_edge)sc.trig.edge;
    t->sweep = sc.trig.sweep;
    t->level_uv = (int64_t)*scope_level_of(c) * c->probe;
    t->level_mv = (int)(t->level_uv >= 0 ? (t->level_uv + 500) / 1000 : -((-t->level_uv + 500) / 1000));
    t->coupling = (enum scope_trig_coupling)sc.trig.coupling;
    t->ac = scope_trig_ac();
    t->kind = (enum scope_trig_kind)sc.trig.kind;
    t->when = (enum scope_when)sc.trig.when;
    t->low_ns = sc.trig.low_ns;
    t->up_ns = sc.trig.up_ns;
    t->hold_ns = sc.trig.hold_ns;
    t->nth = sc.trig.nth;
    t->nrej = sc.trig.nrej;
    t->gen = sc.trig.gen;
    t->level2_uv = (int64_t)*scope_level2_of(c) * c->probe;
}

void scope_info(struct scope_info *s) {
    *s = sc.info;
    s->timebase = (uint16_t)sc.tb;
    s->range = sc.ch1.range;
}
const char *scope_vdiv_name(void) { return vdiv_name(sc.ch1.uv); }
const char *scope_timebase_name(void) { return timebase_name(sc.tb); }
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
    const struct chan *s = scope_chan(ch);
    c->on = s->on;
    c->range = s->range;
    c->pos = s->pos;
    c->probe = s->probe;
    c->input = s->input;
    c->bwl = s->bwl;
    c->rec_range = scope_priv_rec_range(s);
    c->rec_pos = (int16_t)scope_priv_rec_pos(s);
    c->uv = s->uv;
    c->rec_uv = sc.running ? s->uv : s->rec_uv;
}

SLOW bool scope_set_input(int ch, enum scope_input in) {
    if ((ch != 1 && ch != 2) || in > SCOPE_IN_GND) return false;
    scope_chan(ch)->input = (uint8_t)in;
    scope_hw->input();
    return true;
}

SLOW bool scope_set_bwl(int ch, bool on) {
    if (ch != 1 && ch != 2) return false;
    scope_chan(ch)->bwl = on;
    scope_hw->bwl();
    return true;
}

unsigned scope_timebase_applied(void) { return sc.tb_applied; }
double scope_timebase_rate_hz(unsigned i) {
    return scope_hw->rate_hz ? scope_hw->rate_hz(i) : timebase_rate(i, !scope_two());
}
const char *scope_timebase_name_of(unsigned i) { return timebase_name(i); }

const char *scope_state_name(enum scope_state s) {
    static const char *const names[] = {"STOP", "AUTO", "TRIG", "READY"};
    return names[s];
}

const volatile uint32_t *scope_trace(uint32_t *count) { return scope_hw->trace(count); }

void scope_measure(int ch, struct scope_meas *m) { scope_hw->measure(ch, m); }
int scope_read_screen(int ch, int8_t *dst, unsigned n) { return scope_hw->screen(ch, dst, n); }
unsigned scope_ref_slots(void) { return scope_hw->ref_slots ? scope_hw->ref_slots() : 0U; }

void scope_ref_column(unsigned slot, int x, int top, int bottom) {
    if (slot < scope_ref_slots()) scope_hw->ref_column(slot, x, top, bottom);
}

void scope_ref_show(unsigned mask) {
    if (scope_ref_slots()) scope_hw->ref_show(mask);
}
bool scope_trace_layer(void) { return (sc.layers & 2U) != 0; }
void scope_window(struct scope_window *w) {
    *w = (struct scope_window){0};  // stock's backend doesn't fill all of it
    scope_hw->window(w);
}
void scope_display(struct scope_display *d) { scope_hw->display(d); }
scope_group_fn scope_gen_group(void) { return scope_hw->gen_group; }
void scope_settled(void) { scope_hw->settled(); }
uint32_t scope_fresh_ms(void) { return scope_hw->fresh_ms(); }

// Stock: 0x11 when stopped or waiting for a trigger (0804165E, 0803F052)
bool scope_redraw_needed(void) { return !sc.running || sc.paused || sc.info.state == SCOPE_READY; }

// The writes of a Stop and a Run (2D, then a full setup), without either: the screen and the status still read running.
// Nothing is written where the record can be read as it runs (an average, which a stop would end).
// rec_range is the range the record was taken at, as at a Stop (scope_deep_restore's gain stays 1).
bool scope_pause(bool on) {
    if (on) {
        if (!sc.running || sc.paused || sc.info.stopping || scope_busy_ms()) return false;
        sc.paused_on = scope_hw->reads_on && scope_hw->reads_on();
        if (!sc.paused_on) hw_run(false);
        rec_note();
        sc.paused = true;
        return true;
    }
    if (!sc.paused) return false;
    sc.paused = false;
    if (sc.running && !sc.paused_on) {
        hw_run(true);
        setup_current();
    }
    return true;
}

bool scope_paused(void) { return sc.paused; }
uint32_t scope_busy_ms(void) { return scope_hw->busy_ms ? scope_hw->busy_ms() : 0U; }
bool scope_has_record(void) { return !scope_hw->has_record || scope_hw->has_record(); }

// Stock resumes a running acquisition with a full setup (08023FA6). Stopped, the screen's window over the record.
void scope_deep_restore(void) {
    if (sc.running && !sc.paused) {
        setup_current();
        return;
    }
    scope_hw->view();
}

uint8_t scope_priv_rec_range(const struct chan *c) { return sc.running ? c->range : c->rec_range; }
int scope_priv_rec_pos(const struct chan *c) { return sc.running ? c->pos : c->rec_pos; }
uint16_t scope_priv_range_mv(int r) { return ranges[r].mv; }
bool scope_priv_rolls(unsigned t) { return rolls(t); }

// ---- horizontal position: the interface ----

int32_t scope_hoff(void) { return roll_now() ? roll_h : hoff; }
bool scope_can_autoset(void) { return scope_hw->autoset; }
bool scope_can_selfcal(void) { return scope_hw->selfcal(); }
int32_t scope_hoff_setting(void) { return hoff; }
bool scope_hoff_rolling(void) { return roll_now(); }
int32_t scope_hoff_shown(void) { return sc.h_win; }
bool scope_hoff_pending(void) { return !roll_now() && !sc.running && (hoff != sc.h_win || scope_timebase_waits()); }

bool scope_set_hoff(int32_t h) {
    int32_t lo, hi;
    if (roll_now()) {  // stock: keys do nothing and a SCPI value is only kept until the roll ends, within the limits
        hoff_limits(&lo, &hi);
        roll_h = h < lo ? lo : h > hi ? hi : h;
        return h >= lo && h <= hi;
    }
    set_limits(&lo, &hi);
    hoff = h < lo ? lo : h > hi ? hi : h;
    hoff_ps = ps_of(hoff - tref_col, sc.tb);
    hoff_commit();
    log_printf("horizontal position %ld columns (%ld requested), 15/17 for %s", (long)hoff, (long)h,
               timebase_name(sc.tb));
    return h >= lo && h <= hi;
}

// The saved setting comes back whatever the screen is doing now; the clamp is the running one
SLOW void scope_hoff_restore(int32_t h) {
    int32_t lo, hi;
    run_limits(&lo, &hi);
    hoff = h < lo ? lo : h > hi ? hi : h;
    hoff_ps = ps_of(hoff - tref_col, sc.tb);
    if (sc.running) setup_current();
}

enum scope_tref scope_tref(void) {
    return tref_col > 0 ? SCOPE_TREF_LEFT : tref_col < 0 ? SCOPE_TREF_RIGHT : SCOPE_TREF_CENTER;
}

SLOW void scope_set_tref(enum scope_tref r) {
    tref_col = r == SCOPE_TREF_LEFT ? SCOPE_TREF_COLUMNS : r == SCOPE_TREF_RIGHT ? -SCOPE_TREF_COLUMNS : 0;
    hoff_ps = 0;
    hoff_recompute();
    if (!roll_now()) hoff_commit();  // rolling: at the roll's end
    log_printf("trigger point at division %d of 12", 6 - (int)tref_col / COUNTS_PER_DIV);
}

void scope_hoff_home(void) { scope_set_hoff(tref_col); }

bool scope_hoff_step(int32_t columns) {
    if (roll_now()) return false;
    int32_t before = hoff;
    scope_set_hoff((int32_t)hclamp((int64_t)hoff + columns));
    return hoff != before;
}
