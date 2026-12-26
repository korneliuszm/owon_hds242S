// The scope's backend for Owon's gateware (scope_hw.h): every register write and read, in stock's order
// (docs/re/fpga-registers.md "Sequences"; the boot as logged over SWD, out/firmware/swd-boot.log lines 1-234).
#include "hot.h"
#include "scope_hw.h"

#include "board.h"
#include "boardmap.h"
#include "cal.h"
#include "ctrfilter.h"
#include "deepread.h"
#include "fpga.h"
#include "log.h"
#include "scope_priv.h"
#include "screenfreq.h"
#include "timebase.h"

// Stock switches the attenuator (a change of 0x2A) between a 0xAE/0x7F pulse: both 1, 100 ms before 0x2A and 0x58
// are written, back to 0 about 400 ms after that from the main loop (08015E1C, 080235C8; swept in emulation)
#define RELAY_SETTLE_MS 100U
#define RELAY_HOLD_MS 400U

// Acquisition setup (fpga-registers.md, "Full acquisition setup"); 8K record
struct acq {
    uint32_t div, start, step, count, pre, post, len;
    int32_t shift;  // regs 0x22/0x23
    uint16_t mul, interp, comp, roll;
};

// The pass stock makes before its settings are loaded (swd-boot.log lines 22-53): fixed numbers
static const struct acq boot_defaults = {250, 0xFA0, 1, 300, 0xFC0, 0xFC0, 8000, -23, 1, 0, 0x96, 0};

static bool ch2_applied;
static struct {  // attenuator relays: reg 0x2A as written, and the pulse that switches them
    uint16_t att;
    bool armed, pulsing;  // armed once the boot setup is done (stock's boot pulses nothing)
    uint32_t off_at;
} relay;
static int roll_reg = -1;  // last reg 0x26, -1 before the first setup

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

static void put32(uint8_t reg, uint32_t v) {  // the same past the trace (the record read), as stock's 080153FA
    fpga_write(reg, (uint16_t)v);
    fpga_write((uint8_t)(reg + 1), (uint16_t)(v >> 16));
}

static uint32_t rd32(uint8_t reg) { return fpga_read(reg) | (uint32_t)fpga_read((uint8_t)(reg + 1)) << 16; }

static void wait_ms(uint32_t ms) {
    uint32_t t0 = board_millis();
    while (board_millis() - t0 < ms) board_watchdog_feed();
}

static const volatile uint32_t *stock_trace(uint32_t *count) {
    *count = trace_n;
    return trace;
}

// ---- front end ----

static void fe_link(void) {
    wr(0x37, (uint16_t)sc.ch1.pos);
    wr(0x38, (uint16_t)(scope_two() ? sc.ch2.pos : sc.ch1.pos));
    wr(0x29, scope_fe_input());
}

// One channel: both ADC halves follow CH1's range (0x5A = 0x59 + half); two: 0x5A is CH2's own trim
static void fe_trim(void) {
    wr(0x59, scope_fe_trim(sc.ch1.range));
    wr(0x5A, scope_fe_trim_b());
}

// Stock's pulse (08015E1C mode 0): after the trims, before 0x2A and 0x58; blocks as stock does (the watchdog is fed)
static void relay_pulse(void) {
    wr(0xAE, 1);
    wr(0x7F, 1);
    wait_ms(RELAY_SETTLE_MS);
    relay.off_at = board_millis() + RELAY_HOLD_MS;
    relay.pulsing = true;
}

static void relay_release(void) {
    if (!relay.pulsing) return;
    wr(0xAE, 0);
    wr(0x7F, 0);
    relay.pulsing = false;
}

// Stock's main loop ends the pulse (08015E1C mode 2); in every screen, so a switch away does not leave AE/7F high
static void relay_poll(void) {
    if (relay.pulsing && (int32_t)(board_millis() - relay.off_at) >= 0) relay_release();
}

static bool relay_pulsing(void) { return relay.pulsing; }

// CH2's code joins 0x58 only once CH2's settings are applied, as at stock's boot (swd-boot.log line 57). The
// attenuator bits follow the ranges; the pulse comes only when they change (500 mV-10 V steps leave 0x2A alone).
static void fe_gain(void) {
    uint16_t att = scope_fe_att();
    if (relay.armed && att != relay.att) relay_pulse();
    wr(0x2A, att);
    relay.att = att;
    wr(0x58, scope_fe_gain(ch2_applied));
}

// CH1 alone: B2 = 0, B3 = interleave offset at CH1's position, clip limits symmetric around it.
// Two channels: no interleave, full clip range (stock's CH2 on, sweep-channel.txt).
static void fe_interleave(void) {
    int32_t off, m;
    scope_fe_interleave(&off, &m);
    wr(0xB2, 0);
    wr(0xB3, (uint16_t)off);
    wr(0xB4, (uint16_t)m);
    wr(0xB5, (uint16_t)m);
    wr(0xB6, (uint16_t)-m);
    wr(0xB7, (uint16_t)-m);
}

// Stock's 08021278 (cal.c): level counts + position, clamped, 12-count hysteresis on the edge's side
static void fe_levels(int ch) {
    struct chan *c = scope_chan(ch);
    int16_t up, lo;
    cal_trig(*scope_level_of(c), scope_priv_range_mv(c->range), scope_level_pos(c), sc.trig.edge == SCOPE_EDGE_FALL, &up, &lo);
    wr(ch == 1 ? 0x33 : 0x35, (uint16_t)up);
    wr(ch == 1 ? 0x34 : 0x36, (uint16_t)lo);
}

static void fe_pos(int ch, bool zero) {
    wr(ch == 1 ? 0x50 : 0x51, zero ? 0 : scope_fe_pos_dac(ch));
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

static void stock_position(int ch) {
    fe_link();
    fe_pos(ch, false);
    fe_levels(ch);
}

// Stock's :CH2:DISPlay ON/OFF (emulated, sweep-channel.txt). OFF also rewrites B2-B7 for one channel, which stock
// leaves at the two-channel values.
SLOW static void stock_ch2(bool on) {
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
    }
}

static void stock_input(void) { wr(0x29, scope_fe_input()); }

// Reg 2E is never written by stock; its power-on value is no limit. Bit 0 limits CH1 (measured), bit 1 CH2 (assumed)
static void stock_bwl(void) { wr(0x2E, (uint16_t)(sc.ch1.bwl | sc.ch2.bwl << 1)); }

// The trims reach the FPGA through the registers stock writes them to: 5A and B3 again for CH1's range (no relay,
// no attenuator), D0 with its strobe when it moved
SLOW static void stock_trims(bool d0, bool zero1, bool zero2) {
    if (d0) {
        wr(0xD0, scope_fe_d0());
        wait_ms(2);
        wr(0xD1, 1);
    }
    fe_trim();
    if (zero1) fe_pos(1, false);  // the position DAC takes the zero trim (and rewrites B2-B7, unchanged)
    if (zero2) fe_pos(2, false);
    fe_interleave();
}

// ---- acquisition ----

// 250 MS/s (0x14 = 2) only with one channel on; trigger delay from the record (08038EA4) per timebase
static void acq_of(unsigned t, int32_t h, struct acq *a) {
    struct timebase_acq w;
    timebase_acq_roll(t, !scope_two(), scope_priv_rolls(t), &w);
    *a = (struct acq){w.div, w.start, w.step, w.count, w.pre, w.post, TIMEBASE_DEPTH, 0, w.mul, w.interp, 0,
                      w.roll ? 1 : 0};
    timebase_trigger(t, !scope_two(), TIMEBASE_DEPTH, h, &a->pre, &a->post);
    struct cal_tdelay d;
    if (sc.cal.tdelay_ok && cal_tdelay(CAL_REC, w.rate_msps, w.step, w.interp, true, h, &d)) {
        a->shift = d.shift;
        a->comp = d.r24;
    } else {
        timebase_fallback_shift(t, &a->shift, &a->comp);  // stock's on this unit, one channel
    }
}

static void setup(const struct acq *a, uint16_t lay) {
    wr(0x27, scope_chan_mask());
    wr(0x03, lay);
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
    wr(0x27, scope_chan_mask());
}

// The offset in 15/17 (and 24 at interpolated timebases); rolling, scope.c passes h = 0
static void stock_capture(void) {
    struct acq a;
    acq_of(sc.tb, sc.h_win, &a);
    setup(&a, sc.layers);
}

static void stock_layers(void) { wr(0x03, sc.layers); }

// Trigger word (08041BE8): edge bit 0, sweep bits 13:12 (the running one: scope_choose_sweep), source bit 14; then
// coupling 0x2F (0 DC, 1 AC)
static void write_trigger(void) {
    wr32(0x31, (sc.trig.edge == SCOPE_EDGE_FALL ? 1U : 0U) | (uint32_t)sc.trig.sweep_hw << 12 | (uint32_t)(sc.trig.source - 1) << 14);
    wr(0x2F, sc.trig.coupling ? 1U : 0U);
}

// Reg 30 (stock's 08015A68): one frame without a trigger; Single then completes (3E = 1, scope_poll stops)
static void stock_force(void) { wr(0x30, sc.trig.source); }

static void stock_run(bool run) { wr(0x2D, run ? 0 : 1); }

// Reg 2B: 0 sample, 1 peak detect (stock's acquire mode; the boot writes 0)
static void stock_peak(bool on) { wr(0x2B, on ? 1 : 0); }

// Stopped, stock leaves the deep window; we rewrite the screen's as its stopped redraw 0804132C(1) does, so readouts
// and display match again
static void stock_view(void) {
    struct acq a;
    acq_of(sc.tb_applied, sc.h_win, &a);
    wr(0x03, sc.layers);
    wr32(0x22, (uint32_t)a.shift);
    wr32(0x1C, sc.pan.on ? (uint32_t)sc.pan.start : a.start);
    wr32(0x1E, a.step);
    wr32(0x20, a.count);
    wr(0x25, a.interp);
    wr(0x24, a.comp);
    wr(0x27, scope_chan_mask());
    wr(0x60, sc.pan.on ? sc.pan.first : 0);
    wr(0x61, sc.pan.on ? sc.pan.last : 0x12B);
    for (int k = 0; k < 2; k++) {  // stock's 08023090: drawn = (sample - pos) x gain + pos, pos as at the stop
        const struct chan *c = k ? &sc.ch2 : &sc.ch1;
        uint32_t g = ((uint32_t)scope_priv_range_mv(c->rec_range) << 10) / scope_priv_range_mv(c->range);
        wr((uint8_t)(0x6C + k), (uint16_t)(g > 0xFFFFU ? 0xFFFFU : g));
        wr((uint8_t)(0x6E + k), (uint16_t)c->pos);
        wr((uint8_t)(0x70 + k), (uint16_t)-c->pos);
    }
    wr(0x11, 1);
}

// The trigger's record sample: post before the end, less the trigger path's 28 ns (45 at 250 MS/s), plus the fine
// delay 24 taken as 8 bits (-6 puts it 250 samples on; Tools-Bench tbcheck.py, 2026-12-02)
static double record_trigger(const struct acq *a, double rate_hz) {
    double latency_s = a->mul == 2 ? 45e-9 : 28e-9;
    return (double)a->len - (double)a->post - latency_s * rate_hz + (double)(uint8_t)a->comp;
}

static void stock_window(struct scope_window *w) {
    struct acq a;
    acq_of(sc.tb_applied, 0, &a);
    if (sc.pan.on) a.start = (uint32_t)sc.pan.start;
    // Readout column 0 in the deep record: 1C + 22 + 7 columns - 5, exact from 200 ns to 50 ms/div with 1E = 2-25
    // (Tools-Bench deepcheck.py window, 2026-11-30); 100 ns (one value a column) is 1C + 22 + 4, exact on the scope
    // (2026-11-30). Interpolated timebases: col16 below
    w->start = (int32_t)a.start + a.shift + (a.step == 1 && a.interp == 1 ? 4 : 7 * (int32_t)a.step - 5);
    w->step = a.step;
    w->columns = 300;
    w->rate_hz = timebase_rate(sc.tb_applied, !scope_two());  // nominal: stock's slow dividers are one below
    w->len = a.len;
    w->roll = a.roll != 0;
    w->shift = a.shift;
    struct acq c;  // the capture's own: stopped, the offset it ran at, not the pan's
    int32_t h = !sc.running && sc.cap.valid ? sc.cap.h : sc.h_win;
    acq_of(sc.tb_applied, h, &c);
    w->trig = record_trigger(&c, w->rate_hz);
    if (a.step == 1 && a.interp > 1) {  // the trigger is drawn at x 160 - h, column 148 - h; no pan here (pannable)
        w->col16 = 65536U / a.interp;
        w->start16 = (int64_t)((float)w->trig * 65536.0f) - (int64_t)(148 - h) * w->col16;
    }
    w->pre = c.pre;
    w->post = c.post;
    w->comp = (int16_t)c.comp;
}

// The trigger h columns left of the centre; the map as WAV:VIEW? maps the window: the columns' samples from 100 ns/div,
// faster (a column under a sample) 150 - h columns before the trigger
static void stock_display(struct scope_display *d) {
    unsigned tb = sc.tb_applied;
    *d = (struct scope_display){.trig_x = -sc.h_win, .s_per_col = (float)timebase_ns(tb) / 25e9f,
                                .rate_hz = (float)timebase_rate(tb, !scope_two())};
    struct scope_window w;
    stock_window(&w);
    if (w.roll || !w.len) return;
    d->map_len = w.len;
    d->map_trig = w.trig >= 0 ? (int32_t)w.trig : -1;
    if (timebase_ns(tb) >= 100 && w.step >= 1) {
        d->map_start = w.start;
        d->map_span = (int32_t)(w.step * w.columns);
    } else {
        float col = (float)timebase_ns(tb) * 1e-9f / 25.0f * (float)w.rate_hz;
        d->map_start = (int32_t)((float)w.trig - (float)(150 - sc.h_win) * col);
        d->map_span = (int32_t)(col * 300.0f + 0.5f);
    }
}

// A whole record after the acquisition's last restart: its length and an eighth, plus 5 ms; rolling, at once
static uint32_t stock_fresh_ms(void) {
    struct scope_window w;
    stock_window(&w);
    if (w.roll || !(w.rate_hz > 0)) return 0;
    float rec_ms = (float)w.len * 1000.0f / (float)w.rate_hz;
    return (uint32_t)(rec_ms * 1.125f) + 5U;
}

static void stock_settled(void) {}  // the boot setup wrote all

// ---- boot and the main loop's pass ----

SLOW static void stock_init(void) {
    struct acq a;
    acq_of(TIMEBASE_BOOT, 0, &a);
    uint16_t t = scope_fe_trim(sc.ch1.range);
    log_printf("cal 59=%04X 5A=%04X 50=%04X 51=%04X B3=%04X D0=%02X 22=%d 24=%04X (stock: 03B3 03A4 3AA3 3E7B "
               "FFF7 12 -147 0000)",
               t, (uint16_t)(t + sc.cal.trim_half), scope_fe_pos_dac(1), scope_fe_pos_dac(2), (uint16_t)sc.cal.il_a,
               sc.cal.d0, (int)a.shift, a.comp);

    wr(0xB8, 1);  // generator off (complement of 0x90)
    wr(0xF8, 1);
    fe_prepass(1);
    setup(&boot_defaults, 1);
    fe_apply(1);
    fe_prepass(2);
    setup(&boot_defaults, 1);
    fe_apply(2);
    wr(0x27, scope_chan_mask());
    fe_link();
    wr(0x2D, 0);  // run
    wr(0xD0, scope_fe_d0());
    wait_ms(2);
    wr(0xD1, 1);
    scope_priv_setup(1);  // stock's boot setups keep the trace layer off; its loop turns it on below
    scope_priv_setup(1);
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
    wr(0xAE, 0);  // relay drive (likely) idle, as stock's loop leaves it
    wr(0x7F, 0);
    relay.armed = true;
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

// 3E = 1: stopped (after 2D = 1, and likely after a Single capture); 3C nonzero: a trigger was seen
static void stock_poll(struct scope_hw_status *st) {
    uint16_t s = fpga_read(0x3E), t = fpga_read(0x3C);
    st->r3e = s;
    st->r3c = t;
    st->max = (int16_t)fpga_read(0x62);
    st->min = (int16_t)fpga_read(0x63);
    meas_levels(st->max, st->min, 0);
    meas_levels((int16_t)fpga_read(0x65), (int16_t)fpga_read(0x66), 1);
    st->stopped = s == 1;
    st->triggered = t != 0;
}

// ---- readings: the measurement registers with the period counter's history (ctrfilter.h), the screen readout
// handshake and the frequency from the screen (screenfreq.h), the whole record ----

#define SCR_FREQ_LAST_TB 8U  // 2 us/div: the screen holds a measurable period only up to about 3 MHz there
// Frames take microseconds up to there: a longer wait is a settling FPGA, and a query must stay inside the BLE
// bridge's 2 s (it waited 1 s after each change and lost the reply, 2026-12-02)
#define SCR_READOUT_MS 100U
static double screen_scan(int ch, int max, int min, int pos, int32_t *sq);

// The period counter's (periods, span): the reads of the last second at these settings, and enough of them (3) to
// take the group that agrees (ctrfilter.h). The pair flickers at fast timebases; a few ms apart the reads differ.
#define CTR_AGE_MS 1000U
#define CTR_MIN_READS 3U
#define CTR_GAP_MS 2U
static struct {
    int16_t per[CTR_HIST], span[CTR_HIST];
    uint32_t at[CTR_HIST], key;
    unsigned n;
} ctr[2];

static void ctr_push(int k, uint32_t now, int16_t per, int16_t span) {
    if (ctr[k].n == CTR_HIST) {
        for (unsigned i = 1; i < CTR_HIST; i++) {
            ctr[k].per[i - 1] = ctr[k].per[i];
            ctr[k].span[i - 1] = ctr[k].span[i];
            ctr[k].at[i - 1] = ctr[k].at[i];
        }
        ctr[k].n--;
    }
    unsigned i = ctr[k].n++;
    ctr[k].per[i] = per;
    ctr[k].span[i] = span;
    ctr[k].at[i] = now;
}

static void ctr_read(int k, const struct chan *c, int16_t *per, int16_t *span, uint8_t *reads, uint8_t *group) {
    uint32_t now = board_millis();
    uint32_t key = sc.tb_applied | (uint32_t)c->range << 8 | (uint32_t)sc.running << 16 | (uint32_t)scope_two() << 17;
    unsigned keep = 0;  // forget what is old, or taken at other settings
    for (unsigned i = 0; i < ctr[k].n; i++) {
        if (ctr[k].key == key && now - ctr[k].at[i] <= CTR_AGE_MS) {
            ctr[k].per[keep] = ctr[k].per[i];
            ctr[k].span[keep] = ctr[k].span[i];
            ctr[k].at[keep++] = ctr[k].at[i];
        }
    }
    ctr[k].n = keep;
    ctr[k].key = key;
    for (;;) {
        ctr_push(k, now, (int16_t)fpga_read((uint8_t)(0xD4 + k)), (int16_t)fpga_read((uint8_t)(0xDE + k)));
        if (ctr[k].n >= CTR_MIN_READS) break;
        wait_ms(CTR_GAP_MS);
        now = board_millis();
    }
    unsigned g = 0, best = ctr_pick(ctr[k].per, ctr[k].span, ctr[k].n, &g);
    *per = ctr[k].per[best];
    *span = ctr[k].span[best];
    *reads = (uint8_t)ctr[k].n;
    *group = (uint8_t)g;
}

// Reads only; stock reads the same registers for :MEASurement (0803885C), the scaling is oscfmt.c's
static void stock_measure(int ch, struct scope_meas *m) {
    const struct chan *c = scope_chan(ch);
    int k = ch == 2 ? 1 : 0;
    struct acq a;
    acq_of(sc.tb_applied, 0, &a);
    m->on = c->on;
    m->max = (int16_t)fpga_read((uint8_t)(0x62 + 3 * k));
    m->min = (int16_t)fpga_read((uint8_t)(0x63 + 3 * k));
    m->swing = (uint16_t)(m->max > m->min ? m->max - m->min : 0);
    m->vamp = fpga_read((uint8_t)(0xB0 + k));
    m->avg_sum = (int32_t)rd32((uint8_t)(0x68 + 2 * k));
    m->rms_sum = (int32_t)rd32((uint8_t)(0xF4 + 2 * k));
    ctr_read(k, c, &m->periods, &m->span, &m->ctr_reads, &m->ctr_group);
    // The gate counter counts the input itself at every timebase (2026-12-01: 25 MHz at 1 ms/div, 20 Hz at 1 us/div).
    // Stopped, it keeps counting the live input: the last running count goes with the frozen trace (measured 2026-12-01)
    static uint32_t held_cycles[2], held_ticks[2];
    if (sc.running) {
        held_cycles[k] = rd32((uint8_t)(0x41 + 2 * k));
        held_ticks[k] = rd32((uint8_t)(0x45 + 2 * k));
    }
    m->gate_cycles = held_cycles[k];
    m->gate_ticks = held_ticks[k];
    uint8_t w = ch == 2 ? 0xE9 : 0xE0;  // sum, count pairs: PWID, NWID, RTime, FTime
    m->pw_sum = (int16_t)fpga_read(w);
    m->pw_n = (int16_t)fpga_read((uint8_t)(w + 1));
    m->nw_sum = (int16_t)fpga_read((uint8_t)(w + 2));
    m->nw_n = (int16_t)fpga_read((uint8_t)(w + 3));
    m->rt_sum = (int16_t)fpga_read((uint8_t)(w + 4));
    m->rt_n = (int16_t)fpga_read((uint8_t)(w + 5));
    m->ft_sum = (int16_t)fpga_read((uint8_t)(w + 6));
    m->ft_n = (int16_t)fpga_read((uint8_t)(w + 7));
    m->pos = c->pos;
    m->mv = scope_priv_range_mv(scope_priv_rec_range(c)) * c->probe;  // the counts are the record's
    // The FPGA's span counts interpolated samples at 100 ns/div and faster: 20 ns showed 40 MHz as 8 (2026-11-30)
    m->rate_hz = 125e6 * a.mul / a.div * (a.step == 1 ? a.interp : 1U);
    m->values = (uint16_t)a.count;
    m->scr_hz = sc.tb_applied <= SCR_FREQ_LAST_TB && !a.roll ? screen_scan(ch, m->max, m->min, c->pos, &m->rms_sum) : 0;
}

// Stock's readout handshake (fpga-registers.md, "Screen points"); its writes bypass the trace, which keeps setups
static bool readout_begin(int ch, uint8_t *src, uint32_t timeout_ms) {
    *src = ch == 2 ? 0x4C : 0x4B;
    fpga_write(0x3A, 1);
    if (!sc.running || sc.paused) fpga_write(0x11, 1);  // stopped: the FPGA resamples the stored record
    uint32_t t0 = board_millis();
    bool ready;
    while (!(ready = fpga_read(0x3B) == 1) && board_millis() - t0 < timeout_ms) {
        board_watchdog_feed();
    }
    sc.info.readout_wait_ms = board_millis() - t0;
    if (!ready) {
        fpga_write(0x4D, 1);
        sc.info.readout_timeouts++;
        log_printf("readout CH%d: 3B not 1 after %lu ms", ch, sc.info.readout_wait_ms);
        return false;
    }
    (void)fpga_read(*src);  // stock discards the first value
    return true;
}

// At 100 ns/div and faster the FPGA gives 300 values, one per column, and the other 300 reads repeat them
// (2026-11-30): sent as (v, v) pairs the reply covers the screen once, as at every other timebase.
static int stock_screen(int ch, int8_t *dst, unsigned n) {
    uint8_t src;
    if (!readout_begin(ch, &src, SCOPE_READOUT_TIMEOUT_MS)) return -1;
    struct acq a;
    acq_of(sc.tb_applied, 0, &a);
    if (a.count < SCOPE_SCREEN_POINTS) {
        for (unsigned i = 0; i < n / 2; i++) dst[2 * i] = dst[2 * i + 1] = (int8_t)(uint8_t)fpga_read(src);
    } else {
        for (unsigned i = 0; i < n; i++) dst[i] = (int8_t)(uint8_t)fpga_read(src);
    }
    fpga_write(0x4D, 1);
    sc.info.readouts++;
    return (int)n;
}

// The signal's frequency from the period the screen shows, 0 if it shows no period (screenfreq.h). Streams the
// readout, so it needs no buffer. At one value per column it also replaces *sq, the RMS sum: the FPGA's F4/F5 is
// wrong there (a 1.24 V RMS sine read 0.73 or 1.77 V by where it fell, 2026-12-02); 300 values, as oscfmt divides.
static double screen_scan(int ch, int max, int min, int pos, int32_t *sq) {
    struct sf f;
    sf_init(&f, max, min);
    struct acq a;
    acq_of(sc.tb_applied, 0, &a);
    bool single = a.count < SCOPE_SCREEN_POINTS;
    uint8_t src;
    if ((!f.ok && !single) || !readout_begin(ch, &src, SCR_READOUT_MS)) return 0;
    int32_t s = 0;
    for (unsigned c = 0; c < SCOPE_SCREEN_POINTS / 2; c++) {
        int v = (int8_t)(uint8_t)fpga_read(src);
        if (!single) v = (v + (int8_t)(uint8_t)fpga_read(src)) / 2;
        else s += (v - pos) * (v - pos);
        if (f.ok) sf_push(&f, v);
    }
    fpga_write(0x4D, 1);
    if (single) *sq = s;
    if (!f.ok) return 0;
    float cols;
    if (!sf_period(&f, single ? SF_MIN_COLS : SF_MIN_COLS_PAIRS, &cols)) return 0;
    return 1e12 / ((double)cols * (double)timebase_col_ps(sc.tb_applied));
}

// Stock's 080237F0: poll every pass until 1; the watchdog is fed while waiting
static bool wait_flag(uint8_t reg, uint32_t *waited, void (*waiting)(void)) {
    uint32_t t0 = board_millis();
    bool ok;
    while (!(ok = fpga_read(reg) == 1) && board_millis() - t0 < DEEP_TIMEOUT_MS) {
        board_watchdog_feed();
        relay_poll();  // a range change's relay pulse still ends after 400 ms, not when the read does
        if (waiting) waiting();
    }
    *waited = board_millis() - t0;
    return ok;
}

// 4E after 39 = 1. The 1 MB board's FPGA image raises it only after 11 = 1, written once the paused acquisition lets it
// take: one write at a fixed delay missed at some timebases, 11 = 1 every ms brought 4E in 7 of 7 tries, after 1-14 ms
// (500 us/div 7-9 ms; 2026-12-20). On slow timebases it takes about a record's length, so an attenuator pulse ends here too.
static bool wait_mode(uint32_t *waited, void (*waiting)(void)) {
    if (!boardmap()->is_1m) return wait_flag(0x4E, waited, waiting);
    uint32_t t0 = board_millis(), poked = t0 - 1U;
    bool ok;
    while (!(ok = fpga_read(0x4E) == 1) && board_millis() - t0 < DEEP_TIMEOUT_MS) {
        if (board_millis() != poked) {
            poked = board_millis();
            fpga_write(0x11, 1);
        }
        board_watchdog_feed();
        relay_poll();
        if (waiting) waiting();
    }
    *waited = board_millis() - t0;
    return ok;
}

// Stock's whole-record read (08023F00, window 0804160C, blocks 0803EFCC), our code; past the trace, as the screen
// readout's. scope_deep_restore() puts the acquisition setup back.
static bool stock_record(int ch, int8_t *dst, uint32_t first, unsigned n, uint32_t len, struct deep_info *d) {
    uint8_t src = ch == 2 ? 0x4C : 0x4B;
    if (first) return false;  // the readout starts at the record's first sample: callers read from 0 (8000 fit)
    bool ok = false;
    const char *what = "4E";
    fpga_write(0x39, 1);  // deep-read mode
    bool mode_ok = wait_mode(&d->mode_wait_ms, d->waiting);
    if (d->ready) d->ready();
    if (mode_ok) {
        what = "3B";
        put32(0x22, 0);  // window: no shift, from sample 0, one sample per value, the whole record
        put32(0x1C, 0);
        put32(0x1E, 1);
        put32(0x20, len);
        fpga_write(0x25, 1);
        if (scope_redraw_needed()) fpga_write(0x11, 1);
        fpga_write(0x3A, 1);
        ok = wait_flag(0x3B, &d->ready_wait_ms, d->waiting);
    }
    if (ok) {
        // The first two reads aren't samples; every later read is the next one, so stock's two discards
        // per block of 600 drop 2 samples each (loopback, 2026-11-30). Blocks only pace the watchdog.
        (void)fpga_read(src);
        (void)fpga_read(src);
        for (unsigned done = 0; done < n;) {
            unsigned k = n - done < DEEP_BLOCK ? n - done : DEEP_BLOCK;
            for (unsigned i = 0; i < k; i++) dst[done + i] = (int8_t)(uint8_t)fpga_read(src);
            done += k;
            board_watchdog_feed();
        }
    }
    fpga_write(0x39, 0);
    fpga_write(0x4D, 1);
    if (!ok) {
        log_printf("deep read CH%d: %s not 1 after %lu ms", ch, what,
                   (unsigned long)(what[1] == 'B' ? d->ready_wait_ms : d->mode_wait_ms));
    }
    return ok;
}

static void stock_wait_stop(void) {
    uint32_t waited;
    if (!wait_flag(0x3E, &waited, 0)) log_printf("deep hold: 3E not 1 after %lu ms", (unsigned long)waited);
}

static uint32_t stock_depth(void) { return TIMEBASE_DEPTH; }

static bool st_selfcal(void) { return true; }

const struct scope_hw scope_hw_stock = {
    .depth = stock_depth,
    .depth_max = TIMEBASE_DEPTH,
    .autoset = true,
    .selfcal = st_selfcal,
    .init = stock_init,
    .poll = stock_poll,
    .relay_poll = relay_poll,
    .relay_release = relay_release,
    .relay_pulsing = relay_pulsing,
    .channel = fe_apply,
    .position = stock_position,
    .ch2 = stock_ch2,
    .input = stock_input,
    .bwl = stock_bwl,
    .trims = stock_trims,
    .levels = fe_levels,
    .trigger = write_trigger,
    .force = stock_force,
    .run = stock_run,
    .peak = stock_peak,
    .hires = 0,      // no high resolution
    .set_depth = 0,  // 8000 only (stock's 4000 is not modelled)
    .capture = stock_capture,
    .layers = stock_layers,
    .view = stock_view,
    .window = stock_window,
    .display = stock_display,
    .shown = 0,  // its record follows the setup
    .gen_group = 0,  // no group: the generator is always driven
    .settled = stock_settled,
    .fresh_ms = stock_fresh_ms,
    .measure = stock_measure,
    .screen = stock_screen,
    .record = stock_record,
    .wait_stop = stock_wait_stop,
    .trace = stock_trace,
};
