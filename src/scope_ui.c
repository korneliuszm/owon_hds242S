#include "scope_ui.h"

#include <string.h>

#include "autoset.h"
#include "battery.h"
#include "beep.h"
#include "board.h"
#include "boardmap.h"
#include "decode_scpi.h"
#include "dlog_app.h"
#include "res.h"
#include "deepread.h"
#include "frame.h"
#include "gateware_ui.h"
#include "gen.h"
#include "gen_ui.h"
#include "genwave.h"
#include "gwinstall.h"
#include "hot.h"
#ifdef BOARD_HDS242S_V12
#include "fft_app.h"
#include "xy_app.h"
#include "mbdiag.h"
#endif
#include "ui/gen_screen.h"
#include "keys.h"
#include "lcd.h"
#include "log.h"
#include "modes.h"
#include "oscfmt.h"
#include "powermgr.h"
#include "refs.h"
#include "refs_app.h"
#include "scope.h"
#include "scope_keys.h"
#include "selfcal.h"
#include "selfcal_ui.h"
#include "settings.h"
#include "ui/fonts.h"
#include "ui/menu_scope.h"
#include "ui/scope_screen.h"
#include "ui_time.h"
#include "sysmenu.h"
#include "timebase.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "usb.h"
#include "vdiv.h"
#include "wav_calc.h"

#define DRAW_MS 50U      // at most 20 frames a second (owner, 2026-12-10: the FPGA draws the trace itself)
#define CHECK_MS 10U     // look for changes this often
#define MEAS_MS 500U     // measurement panel refresh
#define TOAST_MS 1500U
#define DECODE_FROM_BOOT_MS 4000U  // V12: no decode capture before this (below)
#define SER_WAIT_MS 3000U  // the UART trigger, Auto baud, Normal: this long without a trigger, then a hint
#define DECODE_MS 500U   // a decode capture this often while a protocol is chosen (each stops acquisition briefly)
#define LIST_X0 80       // running: decoded frames listed from here (columns) or, if longer, the tag's end,
#define LIST_GAP 2       // one box per frame,
#define LIST_W 21        // wide enough for "4F" or "50W"; wider where the text is ("ID123", "114" in decimal)
#define COUNTS_PER_DIV 25

static ui_menu_t menu;
static ui_scope_view_t view;
static uint64_t shown;  // gfx_view_hash of the view last drawn
static bool force = true;
static uint32_t last_draw, last_check, last_meas, last_decode, toast_until;
static uint32_t decode_gap = DECODE_MS;  // between decode captures: on the 1 MB board it grows with the time they take
static uint32_t cards_start;  // the F-key or arrow that brought the cards up
static bool cards_on;         // a latch, not a deadline (no wrap); fill() copies it into the view it clears
#define CARDS_MS 4000U

static bool box_open(void) { return view.msg_title || autoset_active() || selfcal_active() || gateware_ui_writing(); }

// F1-F4 and the arrows bring up the cards: their titles say what the arrows move (owner, 2026-12-05). Not under a
// message or progress box: the trim results' table reaches into the cards' rows
static void cards_key(int key, uint32_t now) {
    if (box_open()) return;
    if ((key >= KEY_F1 && key <= KEY_F4) || (key >= KEY_UP && key <= KEY_RIGHT)) {
        cards_start = now;
        cards_on = true;
    }
}
static bool dec_running = true;
#ifdef BOARD_HDS242S_V12
static bool fft_keys(void);
static bool fft_focus;  // the FFT view is shown and owns the arrows (F1-F3 hand them back to Scale, Position and Trigger)
#endif
#ifndef BOARD_HDS242S_V12
#define fft_keys() false
#endif
static const char *about_text;
static bool confirm;  // the message box asks Restore defaults: F1 does it, any other key cancels

// Settings kept here: what the panel measures, and the screen (brightness, dim, auto-off: powermgr.c)
static uint8_t meas_ch = 1;
static bool meas_both;  // Source Both: CH1 and CH2 panels while CH2 is on (meas_ch stays for one panel)
static uint16_t meas_on = 1U << 0 | 1U << 2 | 1U << 3 | 1U << 4;  // Freq, Pk-pk, Max, Min (bit = row in MEAS)
static bool readouts = true;
static bool grid = true;  // the FPGA's frame and grid dots
// Measure > Span = Record: stopped, the voltage items come from the stored record, read once per stop and setting
static bool span_record;
// Trigger > Save on Single: a finished Single (scope_info.singles moved) makes a save due this long after, once the
// stopped trace, STOP and a panel refresh from it are on the screen
#define SINGLE_SAVE_MS 700U
static bool single_save, save_due;
static bool dec_table;    // Decode > View: the table instead of the strip
static unsigned dec_top;  // the table's first row shown (frame index), kept within the last capture's frames
static uint32_t singles_seen, save_at;
static uint32_t stops_seen;     // scope_info.stops: another stopped record, so another segment shown
static bool stop_wait_seen;  // scope_info.stopping as last seen: a toast when a Stop starts waiting
static struct {
    bool ok, shown;  // shown: the last panel refresh used it
    uint32_t key;
    struct wav_meas w;  // wav_calc.c, as WAV:MEAS?: volts at the tip
} rec;

static const struct {
    uint16_t id;
    const char *name;
    enum oscfmt_item item;
    const char *unit;
} MEAS[] = {
    {UI_MEAS_FREQ, "Freq", OSCFMT_FREQ, "Hz"},   {UI_MEAS_PERIOD, "Period", OSCFMT_PERIOD, "s"},
    {UI_MEAS_PKPK, "Pk-pk", OSCFMT_PKPK, "V"},   {UI_MEAS_MAX, "Max", OSCFMT_MAX, "V"},
    {UI_MEAS_MIN, "Min", OSCFMT_MIN, "V"},       {UI_MEAS_MEAN, "Mean", OSCFMT_AVERAGE, "V"},
    {UI_MEAS_RMS, "RMS", OSCFMT_RMS, "V"},       {UI_MEAS_RISE, "Rise", OSCFMT_RTIME, "s"},
    {UI_MEAS_FALL, "Fall", OSCFMT_FTIME, "s"},
    {UI_MEAS_COUNTER, "Counter", OSCFMT_FREQ, "Hz"}, {UI_MEAS_DUTY, "Duty", OSCFMT_DUTY, "%"},  // 2026-12-01
    {UI_MEAS_AMP, "Amp", OSCFMT_VAMP, "V"},  // 2026-12-04
};
#define MEAS_N (sizeof MEAS / sizeof MEAS[0])
_Static_assert(MEAS_N == SCOPE_UI_MEAS_ITEMS, "settings.c checks the panel's bits against SCOPE_UI_MEAS_ITEMS");
static char meas_text[2][MEAS_N][14];  // [0]: the one panel's channel, or CH1 with Both; [1]: CH2 with Both

bool scope_ui_meas_both(void) { return meas_both; }

void scope_ui_set_meas_both(bool on) {
    meas_both = on;
    last_meas = 0;
    force = true;
}

void scope_ui_prefs(uint16_t *on, uint8_t *ch, bool *shown_panel) {
    *on = meas_on;
    *ch = meas_ch;
    *shown_panel = readouts;
}

SLOW void scope_ui_set_prefs(uint16_t on, uint8_t ch, bool shown_panel) {
    meas_on = (uint16_t)(on & ((1U << MEAS_N) - 1U));
    meas_ch = ch == 2 ? 2 : 1;
    readouts = shown_panel;
    last_meas = 0;
    force = true;
}

static int meas_row(uint16_t id) {
    for (unsigned i = 0; i < MEAS_N; i++) {
        if (MEAS[i].id == id) return (int)i;
    }
    return -1;
}

// ---- channels ----

static int level_rows(int64_t level_uv, const struct scope_channel *src) {
    long long uv = sk_tip_uv(src);  // a division
    long long n = level_uv * COUNTS_PER_DIV;
    return (int)((n + (n < 0 ? -uv / 2 : uv / 2)) / uv);
}

static int32_t whole_mv(int64_t uv) { return (int32_t)(uv >= 0 ? (uv + 500) / 1000 : -((-uv + 500) / 1000)); }

static uint8_t trig_rows_kind = 0xFE;  // the kind the Trigger page's rows were built for; 0xFF stock's

// A menu open on the page stays on the same row where the new rows have it. Not under an open number editor (a
// host's change): its row would move under it, so the rows follow once it closes (review of 3b7d0776).
SLOW static void trig_rows_rebuild(uint8_t want) {
    uint16_t id[UI_MENU_DEPTH] = {0};
    for (unsigned d = 0; d < menu.depth; d++) {
        const ui_menu_level_t *l = &menu.stack[d];
        if (l->page != &ui_trigger_menu) continue;
        if (menu.editing) return;
        id[d] = l->sel < l->page->count ? l->page->items[l->sel].id : 0;
    }
    trig_rows_kind = want;
    unsigned n = ui_trig_rows(want != 0xFF, want);
    for (unsigned d = 0; d < menu.depth; d++) {
        ui_menu_level_t *l = &menu.stack[d];
        if (l->page != &ui_trigger_menu) continue;
        for (unsigned i = 0; i < n; i++) {
            if (ui_trigger_menu.items[i].id == id[d]) l->sel = (uint8_t)i;
        }
        if (l->sel >= n) l->sel = (uint8_t)(n - 1);
        if (l->top > l->sel) l->top = l->sel;
    }
}

// Trigger's rows for the kind set (our gateware's)
static void trig_rows(void) {
    struct scope_trigger t;
    scope_trigger(&t);
    uint8_t want = scope_can_trig_kinds() ? (uint8_t)t.kind : 0xFFU;
    if (want != trig_rows_kind) trig_rows_rebuild(want);
}

// ---- toasts ----

static void toast(const char *a, const char *b, uint32_t now) {
    size_t n = 0;
    for (const char *s = a; s && *s && n + 1 < sizeof view.toast; s++) view.toast[n++] = *s;
    for (const char *s = b; s && *s && n + 1 < sizeof view.toast; s++) view.toast[n++] = *s;
    view.toast[n] = 0;
    toast_until = now + TOAST_MS;
    force = true;
}

// A Stop that waits says why (ours: a capture over the shown record): armed with no trigger in sight, or finishing
SLOW static void stop_wait_toast(uint32_t now) {
    bool armed = scope_busy_ms() == UINT32_MAX;  // Normal or Single past its time, no trigger yet
    toast(armed ? "Waiting for trigger: Stop again to end" : "Waiting for capture: Stop again to end", "", now);
}

// ---- menu ops ----

static uint8_t ref_slot;  // Reference > Slot: where Save and Clear go, 0-3

static int ch_of(uint16_t id) { return id >= UI_CH2_ON && id <= UI_CH2_FINE ? 2 : 1; }

static int32_t op_get(uint16_t id);

// Trigger, Type UART: its own rows
static bool ser_row(uint16_t id) { return id >= UI_SER_EVENT && id <= UI_SER_IDLE; }
SLOW static int32_t ser_get(uint16_t id) {
    struct scope_serial s;
    scope_serial(&s);
    switch (id) {
    case UI_SER_EVENT: return s.event;
    case UI_SER_QUAL: return s.qual;
    case UI_SER_VALUE: return s.value;
    case UI_SER_BASE: return s.ascii;
    case UI_SER_BURST: return (int32_t)s.burst;
    default: return (int32_t)s.idle_us;
    }
}

SLOW static void ser_set(uint16_t id, int32_t v) {
    struct scope_serial s;
    scope_serial(&s);
    switch (id) {
    case UI_SER_EVENT: s.event = (uint8_t)v; break;
    case UI_SER_QUAL: s.qual = (uint8_t)v; break;
    case UI_SER_VALUE: s.value = (uint8_t)v; break;
    case UI_SER_BASE: s.ascii = v != 0; break;
    case UI_SER_BURST: s.burst = (uint32_t)v; break;
    default: s.idle_us = (uint32_t)v; break;
    }
    scope_set_serial(&s);
}

SLOW static bool ser_enabled(uint16_t id) {
    struct scope_serial s;
    scope_serial(&s);
    if (id == UI_SER_EVENT || id == UI_SER_BURST) return true;
    return id == UI_SER_IDLE ? s.burst != 0 : s.event == SCOPE_SE_DATA;
}

// The value as a character with Base ASCII, where it prints; a burst of none as OFF
SLOW static const char *ser_text(uint16_t id) {
    static char t[4] = {'\'', 0, '\'', 0};
    struct scope_serial s;
    scope_serial(&s);
    if (id == UI_SER_BURST) return s.burst ? NULL : "OFF";
    if (id != UI_SER_VALUE) return NULL;
    t[1] = (char)s.value;
    return s.ascii && s.value > ' ' && s.value < 0x7F ? t : NULL;
}

// Type I2C's
static bool i2c_row(uint16_t id) { return id >= UI_I2C_SDA && id <= UI_I2C_ACK; }
SLOW static int32_t i2c_get(uint16_t id) {
    struct scope_i2c s;
    scope_i2c(&s);
    switch (id) {
    case UI_I2C_SDA: return decode_sda() - 1;
    case UI_I2C_EVENT: return s.event;
    case UI_I2C_ADDR: return s.addr_mask ? s.addr : UI_I2C_ADDR_ANY;
    case UI_I2C_DIR: return s.dir;
    case UI_I2C_QUAL: return s.mask || s.mask2 ? s.qual + 1 : 0;
    case UI_I2C_DATA: return s.mask2 ? s.value2 : s.value;
    case UI_I2C_BYTE: return s.nth;
    default: return s.ack;
    }
}

// A value set here is a whole one, and alone: a host's masks and its second byte go with it
SLOW static void i2c_set(uint16_t id, int32_t v) {
    struct scope_i2c s;
    if (v == i2c_get(id)) return;
    scope_i2c(&s);
    switch (id) {
    case UI_I2C_SDA: decode_set_sda((int)v + 1); return;  // the decoder's and the trigger's (sertrig.c)
    case UI_I2C_EVENT: s.event = (uint8_t)v; break;
    case UI_I2C_ADDR:
        s.addr_mask = v < UI_I2C_ADDR_ANY ? 0x7FU : 0U;
        s.addr = (uint8_t)(v & s.addr_mask);
        break;
    case UI_I2C_DIR: s.dir = (uint8_t)v; break;
    case UI_I2C_QUAL:
        if (!v) s.mask = s.mask2 = 0;
        else if (!s.mask && !s.mask2) s.mask = 0xFFU;
        s.qual = (uint8_t)(v ? v - 1 : 0);
        break;
    case UI_I2C_DATA:
        s.value = (uint8_t)v, s.mask = 0xFFU;
        s.value2 = s.mask2 = 0;
        break;
    case UI_I2C_BYTE: s.nth = (uint16_t)v; break;
    default: s.ack = (uint8_t)v; break;
    }
    scope_set_i2c(&s);
}

SLOW static bool i2c_enabled(uint16_t id) {
    struct scope_i2c s;
    scope_i2c(&s);
    if (id == UI_I2C_SDA || id == UI_I2C_EVENT) return true;
    if (id == UI_I2C_ADDR || id == UI_I2C_DIR) return s.event >= SCOPE_IE_ADDRESS;
    if (id == UI_I2C_ACK) return s.event == SCOPE_IE_ADDRESS || s.event == SCOPE_IE_DATA;
    return s.event == SCOPE_IE_DATA && (id != UI_I2C_DATA || s.mask || s.mask2);
}

// A value in hex, or where some of its bits don't matter in binary with x for those: 7 or 8 of them
SLOW static char *masked(char *o, uint8_t v, uint8_t mask, unsigned bits) {
    if (mask == (1U << bits) - 1U) {
        *o++ = "0123456789ABCDEF"[v >> 4];
        *o++ = "0123456789ABCDEF"[v & 15U];
    } else {
        while (bits--) *o++ = mask >> bits & 1U ? (char)('0' + (v >> bits & 1U)) : 'x';
    }
    *o = 0;
    return o;
}

// Any, and what a host set that the digits can't show
SLOW static const char *i2c_text(uint16_t id) {
    static char t[20];
    struct scope_i2c s;
    scope_i2c(&s);
    if (id == UI_I2C_BYTE) return s.nth ? NULL : "Any";
    if (id == UI_I2C_ADDR) {
        if (!s.addr_mask) return "Any";
        if (s.addr_mask == 0x7FU) return NULL;
        masked(t, s.addr, s.addr_mask, 7);
        return t;
    }
    if (id != UI_I2C_DATA) return NULL;
    if (!s.mask2 && !s.mask) return "Any";
    if (!s.mask2 && s.mask == 0xFFU) return NULL;
    char *e = masked(t, s.value, s.mask, 8);
    if (!s.mask2) return t;
    *e++ = ' ';
    masked(e, s.value2, s.mask2, 8);
    return t;
}

// Type's step past I2C while CH2, its second line, is off
SLOW static int32_t i2c_step(int32_t v) {
    if (v != SCOPE_TK_I2C || !scope_can_i2c() || scope_i2c_both()) return v;
    toast("I2C needs CH2 on", "", board_millis());
    return op_get(UI_TRIG_KIND) == SCOPE_TK_SERIAL ? SCOPE_TK_EDGE : SCOPE_TK_SERIAL;
}

// The top bar's words in place of the level while the UART or I2C trigger can't do its work, and the toast that says why
SLOW static const char *ser_warning(const char **why) {
    static const char *const words[SCOPE_SER_STATES] = {NULL, "No baud", "Too fast", "No parity"};
    static const char *const whys[SCOPE_SER_STATES] = {NULL, "No baud rate yet: start edge triggers",
                                                       "Baud rate too high: start edge triggers",
                                                       "No parity set in Decode: no triggers"};
    struct scope_trigger t;
    scope_trigger(&t);
    if (t.kind == SCOPE_TK_I2C && !scope_i2c_both()) {
        if (why) *why = "CH2 is off: CH1's falling edge triggers";
        return "CH2 off";
    }
    enum scope_serial_state st = t.kind == SCOPE_TK_SERIAL ? scope_serial_state(NULL) : SCOPE_SER_OK;
    if (why) *why = whys[st];
    return words[st];
}

SLOW static void ser_warn(uint32_t now) {
    static const char *said;
    static uint32_t waits_since;  // 0: it doesn't
    static uint32_t hinted;       // the rate the hint was given for: once each, not after every rare trigger
    uint32_t baud;
    const char *why;
    struct scope_trigger t;
    struct scope_info si;
    ser_warning(&why);
    scope_trigger(&t);
    scope_info(&si);
    // With Auto a rate that is no longer the line's never triggers, so no record comes to find another in (HDS242S)
    bool can = !why && t.kind == SCOPE_TK_SERIAL && t.sweep == SCOPE_SWEEP_NORMAL && si.running && decode_serial_auto();
    scope_serial_state(&baud);
    if (!can) hinted = 0;
    if (why && why != said) toast(why, "", now);
    said = why;
    if (!can || si.state != SCOPE_READY || hinted == baud) {
        waits_since = 0;
    } else if (!waits_since) {
        waits_since = now ? now : 1;
    } else if (now - waits_since >= SER_WAIT_MS) {
        toast("No trigger: Force checks the baud rate", "", now);
        hinted = baud;
    }
}

static int32_t op_get(uint16_t id) {
    if (i2c_row(id)) return i2c_get(id);
    struct scope_channel c;
    struct scope_trigger t;
    struct scope_info si;
    scope_channel(ch_of(id), &c);
    scope_trigger(&t);
    scope_info(&si);
    int row = meas_row(id);
    if (row >= 0) return (meas_on >> row) & 1U;
    int32_t sys;
    if (sysmenu_get(id, &sys)) return sys;
    if (ser_row(id)) return ser_get(id);
    switch (id) {
    case UI_CH1_ON: case UI_CH2_ON: return c.on;
    case UI_CH1_VDIV: case UI_CH2_VDIV: return (int32_t)vdiv_nearest(c.uv) + 3 * sk_probe_idx(&c);  // at the probe tip
    case UI_CH1_PROBE: case UI_CH2_PROBE: return sk_probe_idx(&c);
    case UI_CH1_COUPLING: case UI_CH2_COUPLING: return c.input;  // ui_input_names: DC, AC, GND
    case UI_CH1_BWLIMIT: case UI_CH2_BWLIMIT: return c.bwl;
    case UI_CH1_FINE: case UI_CH2_FINE: return scope_vdiv_vernier(ch_of(id));
    case UI_DISP_GRID: return grid;
    case UI_REF_SOURCE: return refs_app_source() - 1;
    case UI_REF_SLOT: return ref_slot;
    case UI_REF_SHOW1: case UI_REF_SHOW1 + 1: case UI_REF_SHOW1 + 2: case UI_REF_SHOW1 + 3:  // Off, Fixed, Follow
        if (!((refs_app_mask() >> (id - UI_REF_SHOW1)) & 1U)) return 0;
        return refs_app_follows(id - UI_REF_SHOW1) ? 2 : 1;
    case UI_TB_MODE: return scope_roll_mode();
    case UI_TB_TREF: return (int32_t)scope_tref();
    case UI_ACQ_MODE: return scope_acq();  // Sample, Peak, Hi-res, Average
    case UI_ACQ_AVG: return (int32_t)scope_averages() - 1;  // ui_avg_names
    case UI_ACQ_SEGS: return scope_segments_on() ? (int32_t)scope_segments() + 1 : 0;
    case UI_ACQ_SEG_SHOW: {
        struct scope_segs s;
        scope_segs(&s);
        return s.all;
    }
    case UI_MEAS_SPAN: return span_record;
    case UI_CH1_POS: case UI_CH2_POS: return c.pos * 4;  // hundredths of a division
    case UI_DISP_CURSORS: return sk_cursors()->on;
    case UI_DISP_PERSIST: return scope_persist() && scope_can_persist();
    case UI_DISP_INTERP: return scope_sinc() && scope_can_sinc();  // Linear, Sinc
    case UI_DISP_THIN: return scope_thin() && scope_can_thin();
    case UI_TB_SCALE: return (int32_t)timebase_nearest(si.timebase);  // the list's index (test_timebase checks the lists)
    case UI_TB_FINE: return scope_vernier();
    case UI_TB_POS: {  // hundredths of a division, saturated; past the editor's range the row is read-only (menu.c)
        int32_t h = scope_hoff();
        return h > 250000 ? 1000000 : h < -250000 ? -1000000 : h * 4;
    }
    case UI_TRIG_SOURCE: return t.gen ? 2 : t.source - 1;
    case UI_TRIG_EDGE: return t.edge;
    case UI_TRIG_LEVEL: return t.level_mv;
    case UI_TRIG_SWEEP: return t.sweep;
    case UI_TRIG_COUPLING: return t.coupling;
    case UI_TRIG_SAVE: return single_save;
    case UI_TRIG_KIND: return t.kind;
    case UI_TRIG_LEVEL2: return whole_mv(t.level2_uv);
    case UI_TRIG_WHEN: return t.when;
    case UI_TRIG_TLOW: return (int32_t)t.low_ns;
    case UI_TRIG_TUP: return (int32_t)t.up_ns;
    case UI_TRIG_HOLD: return (int32_t)t.hold_ns;
    case UI_TRIG_NTH: return t.nth;
    case UI_TRIG_NOISE: return t.nrej;
    case UI_TRGOUT: return (int32_t)trigout();
    case UI_TRGOUT_SIGNAL: return trigout_wave();
    case UI_TRGOUT_WIDTH: return (int32_t)trigout_width();
    case UI_TRGOUT_LEVEL: return (int32_t)trigout_level();
    case UI_TRGOUT_INVERT: return trigout_inverted();
    case UI_DEC_VIEW: return dec_table;
    case UI_DEC_LOG: return dlog_app_on();
#ifdef BOARD_HDS242S_V12
    case UI_FFT_SHOW: case UI_FFT_SOURCE: case UI_FFT_WINDOW: case UI_FFT_POINTS: case UI_FFT_UNIT: case UI_FFT_REF:
    case UI_FFT_RANGE: case UI_FFT_MARKER: return fft_app_get((enum fft_field)(id - UI_FFT_SHOW));
    case UI_XY_MODE: case UI_XY_FREQ: case UI_XY_RES: return xy_app_get((enum xy_field)(id - UI_XY_MODE));
#endif
    case UI_MEAS_SOURCE: return meas_both ? 2 : meas_ch - 1;  // CH1, CH2, Both
    case UI_DISP_READOUTS: return readouts;
    case UI_GEN_OUTPUT: return gen_is_on();
    case UI_GEN_SHAPE: return (int32_t)gen_shape_now();  // menu order: gen.h's
    case UI_GEN_WAVE: return gen_user() ? GENWAVE_USER : gen_arb();
    case UI_GEN_FREQ: return gen_ui_value(UI_GEN_ROW_FREQ);
    case UI_GEN_AMP: return gen_ui_value(UI_GEN_ROW_AMP);
    case UI_GEN_OFFSET: return gen_ui_value(UI_GEN_ROW_OFFSET);
    case UI_GEN_LOAD: return gen_load_ohm() != 0;
    case UI_DEC_PROTO: return decode_proto();
    case UI_DEC_SOURCE: return decode_source() - 1;
    case UI_DEC_INPUT: return decode_rx();
    case UI_DEC_RADIX: return decode_radix();
    case UI_DEC_BAUD:
        for (int i = 0; i < UI_BAUD_N; i++) {
            if (ui_baud_rates[i] == (long)decode_baud()) return i;
        }
        return UI_CHOICE_CUSTOM;  // numeric baud from SCPI
    case UI_DEC_BITRATE:
        for (int i = 0; i < UI_CAN_RATE_N; i++) {
            if (ui_can_rates[i] == (long)decode_baud()) return i;
        }
        return 0;
    default: return 0;
    }
}

SLOW static bool ch2_on(void) {
    struct scope_channel c;
    scope_channel(2, &c);
    return c.on;
}

SLOW static void refused(enum trigout_err e) {
    if (e) toast(trigout_why(e), "", board_millis());
}

// The row's steps past a source that isn't there: CH2 off, or Gen refused
SLOW static void set_trig_source(int v) {
    int was = (int)op_get(UI_TRIG_SOURCE);
    if (v == 1 && !ch2_on()) v = was == 0 ? 2 : 0;
    if (v != 2) {
        scope_set_source(v + 1);
        return;
    }
    enum trigout_err e = trigout_source_gen();
    refused(e);
    if (e) scope_set_source(was == 1 ? 1 : ch2_on() ? 2 : 1);
}

// The V/div the row's name V is, which the probe may not allow; false then
SLOW static bool vdiv_named(int ch, int32_t v) {
    struct scope_channel c;
    scope_channel(ch, &c);
    int r = (int)v - 3 * sk_probe_idx(&c);
    return scope_range_settable(r) && scope_set_range_ch(ch, r);
}

// The row's step to a neighbour of the name shown: with Fine on, or from a fine value, the next V/div that way
SLOW static void vdiv_row(uint16_t id, int32_t v) {
    int32_t near = op_get(id), n = 0;
    while (ui_vdiv_names[n]) n++;
    if (v == (near + 1) % n || v == (near + n - 1) % n) sk_vdiv_step(ch_of(id), v == (near + 1) % n);
    else vdiv_named(ch_of(id), v);
}

SLOW static void op_set(uint16_t id, int32_t v) {
    int row = meas_row(id);
    if (row >= 0) {
        meas_on = (uint16_t)(v ? meas_on | 1U << row : meas_on & ~(1U << row));
        last_meas = 0;  // refresh the panel now
        return;
    }
    if (sysmenu_set(id, v)) return;
    if (ser_row(id)) {
        ser_set(id, v);
        return;
    }
    if (i2c_row(id)) {
        i2c_set(id, v);
        return;
    }
    switch (id) {
    case UI_CH2_ON: scope_set_display(2, v != 0); break;
    case UI_CH1_VDIV: case UI_CH2_VDIV: vdiv_row(id, v); break;
    case UI_CH1_PROBE: case UI_CH2_PROBE: scope_set_probe(ch_of(id), v == 3 ? 1000 : v == 2 ? 100 : v == 1 ? 10 : 1); break;
    case UI_CH1_COUPLING: case UI_CH2_COUPLING: scope_set_input(ch_of(id), (enum scope_input)v); break;
    case UI_CH1_BWLIMIT: case UI_CH2_BWLIMIT: scope_set_bwl(ch_of(id), v != 0); break;
    case UI_CH1_FINE: case UI_CH2_FINE: scope_set_vdiv_vernier(ch_of(id), v != 0); break;
    case UI_DISP_GRID: scope_ui_set_grid(v != 0); break;
    case UI_REF_SOURCE: refs_app_set_source((int)v + 1); break;
    case UI_REF_SLOT: ref_slot = (uint8_t)(v & 3); break;
    case UI_REF_SHOW1: case UI_REF_SHOW1 + 1: case UI_REF_SHOW1 + 2: case UI_REF_SHOW1 + 3:
        refs_app_show(id - UI_REF_SHOW1, v != 0);
        if (v) refs_app_set_follow(id - UI_REF_SHOW1, v == 2);
        break;
    case UI_TB_MODE: scope_set_roll((enum scope_roll)v); break;
    case UI_TB_TREF: scope_set_tref((enum scope_tref)v); break;
    case UI_ACQ_MODE: scope_set_acq((enum scope_acq)v); break;  // Hi-res, Average refused under stock's gateware
    case UI_ACQ_AVG: scope_set_averages((unsigned)v + 1U); break;
    case UI_ACQ_SEGS:
        if (v) scope_set_segments_n((unsigned)v - 1U);
        scope_set_segments(v != 0);
        break;
    case UI_ACQ_SEG_SHOW: {
        struct scope_segs s;
        scope_segs(&s);
        scope_segment_show(s.shown, v != 0);
        break;
    }
    case UI_MEAS_SPAN: scope_ui_set_span_record(v != 0); break;
    case UI_CH1_POS: case UI_CH2_POS: scope_set_pos(ch_of(id), (int)((v + (v < 0 ? -2 : 2)) / 4)); break;
    case UI_DISP_CURSORS: sk_cursors_set(v != 0); break;  // on: the arrows move them
    case UI_DISP_PERSIST: scope_set_persist(v != 0); break;
    case UI_DISP_INTERP: scope_set_sinc(v != 0); break;
    case UI_DISP_THIN: scope_set_thin(v != 0); break;
    case UI_TB_SCALE: {
        struct scope_info si;
        scope_info(&si);
        unsigned near = timebase_nearest(si.timebase), n = scope_timebase_count();
        if (scope_vernier() && ((unsigned)v == (near + 1U) % n || (unsigned)v == (near + n - 1U) % n))  // a fine step
            v = (int32_t)scope_timebase_next((unsigned)v == (near + 1U) % n);
        scope_set_timebase((unsigned)v);
        if (scope_timebase_waits()) toast("Timebase at Run", "", board_millis());
        break;
    }
    case UI_TB_FINE: scope_set_vernier(v != 0); break;
    case UI_TB_POS:  // 0.04 div per column
        scope_set_hoff((int32_t)((v + (v < 0 ? -2 : 2)) / 4));
        if (scope_can_zoom() && scope_hoff_pending()) toast("Position at Run", "", board_millis());
        break;
    case UI_TRIG_SOURCE: set_trig_source((int)v); break;
    case UI_TRIG_EDGE: scope_set_edge((enum scope_edge)v); break;
    case UI_TRIG_LEVEL: scope_set_trigger_mv((int)v); break;
    case UI_TRIG_SWEEP: scope_choose_sweep((enum scope_sweep)v); break;
    case UI_TRIG_COUPLING: scope_set_coupling((enum scope_trig_coupling)v); break;
    case UI_TRIG_SAVE: scope_ui_set_single_save(v != 0); break;
    case UI_TRIG_KIND:  // refused under stock's gateware, which shows no Type row
        if (op_get(UI_TRIG_SOURCE) == 2 && v != SCOPE_TK_EDGE && v != SCOPE_TK_NTH)  // Gen's two: each the other's neighbour
            v = op_get(id) == SCOPE_TK_EDGE ? SCOPE_TK_NTH : SCOPE_TK_EDGE;
        v = i2c_step(v);
        if (v == SCOPE_TK_I2C) scope_pick_i2c();
        else scope_set_trig_kind((enum scope_trig_kind)v);
        trig_rows();
        break;
    case UI_TRIG_LEVEL2: scope_set_trigger2_uv((int64_t)v * 1000); break;
    case UI_TRIG_WHEN: scope_set_trig_when((enum scope_when)v); break;
    case UI_TRIG_TLOW: case UI_TRIG_TUP: scope_set_trig_time(id == UI_TRIG_TUP, (uint32_t)v); break;
    case UI_TRIG_HOLD: scope_set_holdoff((uint32_t)v); break;
    case UI_TRIG_NTH: scope_set_nth((unsigned)v); break;
    case UI_TRIG_NOISE: scope_set_noise_reject(v != 0); break;
    case UI_TRGOUT: refused(trigout_set((enum trigout_to)v)); break;
    case UI_TRGOUT_SIGNAL: trigout_set_wave(v != 0); break;
    case UI_TRGOUT_WIDTH: trigout_set_width((uint32_t)v); break;
    case UI_TRGOUT_LEVEL: refused(trigout_set_level((unsigned)v)); break;
    case UI_TRGOUT_INVERT: refused(trigout_set_inverted(v != 0)); break;
    case UI_DEC_VIEW: scope_ui_set_dec_table(v != 0); break;
    case UI_DEC_LOG:
        if (!dlog_app_set(v != 0, board_millis())) toast("Log: no flash", "", board_millis());
        break;
#ifdef BOARD_HDS242S_V12
    case UI_FFT_SHOW: case UI_FFT_SOURCE: case UI_FFT_WINDOW: case UI_FFT_POINTS: case UI_FFT_UNIT: case UI_FFT_REF:
    case UI_FFT_RANGE: case UI_FFT_MARKER:
        fft_app_set((enum fft_field)(id - UI_FFT_SHOW), (int)v);
        if (id == UI_FFT_SHOW && v) xy_app_cancel(), fft_app_set(FFT_F_SHOW, 1);  // one view at a time
        if (id == UI_FFT_SHOW) fft_focus = v != 0;
        break;
    case UI_XY_MODE: case UI_XY_FREQ: case UI_XY_RES:
        if (!xy_app_set((enum xy_field)(id - UI_XY_MODE), (int)v)) toast("Not now: Gen Out or scope busy", "", board_millis());
        if (id == UI_XY_MODE) fft_focus = false;
        break;
#endif
    case UI_MEAS_SOURCE:
        meas_both = v == 2;
        if (v < 2) meas_ch = (uint8_t)(v + 1);
        last_meas = 0;
        break;
    case UI_DISP_READOUTS: readouts = v != 0; break;
    case UI_GEN_OUTPUT: gen_output(v != 0); break;
    case UI_GEN_SHAPE:
        if (v >= GEN_SINE && v < GEN_SHAPES) gen_ui_shape((enum gen_shape)v);  // the output stays, as on the generator screen
        break;
    case UI_GEN_WAVE:  // User with no table loaded is refused
        if (v == GENWAVE_USER) gen_set_user();
        else gen_set_arb((int)v);
        break;
    case UI_GEN_FREQ: gen_ui_apply(UI_GEN_ROW_FREQ, v); break;
    case UI_GEN_AMP: gen_ui_apply(UI_GEN_ROW_AMP, v); break;
    case UI_GEN_OFFSET: gen_ui_apply(UI_GEN_ROW_OFFSET, v); break;
    case UI_GEN_LOAD: gen_set_load(v ? 50 : 0); break;
    case UI_DEC_PROTO: decode_set_proto((enum decode_proto)v); last_decode = 0; break;
    case UI_DEC_SOURCE: decode_set_source((int)v + 1); last_decode = 0; break;
    case UI_DEC_INPUT: decode_set_rx(v != 0); last_decode = 0; break;
    case UI_DEC_BAUD: decode_set_baud((uint32_t)ui_baud_rates[v]); last_decode = 0; break;
    case UI_DEC_BITRATE: decode_set_baud((uint32_t)ui_can_rates[v]); last_decode = 0; break;
    case UI_DEC_RADIX: decode_set_radix((enum decode_radix)v); force = true; break;  // the last decode, shown again
    default: break;
    }
}

// A menu row read or set from elsewhere (menu_scpi.c): the same path as the menu, then a redraw
int32_t scope_ui_setting(uint16_t id) { return op_get(id); }

SLOW void scope_ui_set_setting(uint16_t id, int32_t v) {
    if (id == UI_CH1_VDIV || id == UI_CH2_VDIV) vdiv_named(ch_of(id), v);  // a host names the step, never a fine one
    else op_set(id, v);
    force = true;
}

static void auto_toggle(uint32_t now);


SLOW static void op_action(uint16_t id) {
    char buf[40];
#ifdef BOARD_HDS242S_V12
    if (id == UI_DEC_DIAG) {
        menu.depth = 0;
        mb_open();
        return;
    }
#endif
    if (id == UI_AN_AUTOSET) {
        menu.depth = 0;
        auto_toggle(board_millis());
    } else if (id == UI_AN_HOME || id == UI_AN_LEVEL50) {  // the same as the F2 and F3 holds; the menu closes
        if (id == UI_AN_HOME) sk_home_view(buf, sizeof buf);
        else sk_level_50(buf, sizeof buf);
        menu.depth = 0;
        toast(buf, "", board_millis());
    } else if (id == UI_SYS_ABOUT) {
        view.msg_title = "About";
        about_text = sysmenu_about();
        confirm = false;
        force = true;
    } else if (id == UI_SYS_SELFCAL || id == UI_SYS_TRIMS || id == UI_SYS_TRIMRESET) {
        menu.depth = 0;
        if (id == UI_SYS_SELFCAL) selfcal_ui_ask();
        else if (id == UI_SYS_TRIMS) selfcal_ui_results();
        else selfcal_ui_reset_ask();
    } else if (id == UI_SYS_FPGA) {
        menu.depth = 0;
        gateware_ui_ask();
    } else if (id == UI_DISP_CLEAR) {  // the menu stays open: the trace shows beside it
        if (scope_clear_display()) toast("Display cleared", "", board_millis());
    } else if (id == UI_TRIG_FORCE) {  // the menu stays open: Single's frame shows under it
        toast(scope_force_trigger() ? "Forced" : "Force: Run first", "", board_millis());
    } else if (id == UI_REF_SAVE || id == UI_REF_CLEAR) {  // the menu stays open: the toast shows over it
        bool save = id == UI_REF_SAVE;
        if (save && refs_app_source() == 2 && !ch2_on()) {
            toast("CH2 is off", "", board_millis());
            return;
        }
        enum ref_result r = !res_record_may_read() ? REF_BUSY
                            : save                 ? refs_app_save(ref_slot, refs_app_source())
                                                   : refs_app_clear(ref_slot);
        refs_app_text(buf, ref_slot, r, save);
        toast(buf, "", board_millis());
    } else if (id == UI_SYS_DEFAULTS) {
        view.msg_title = "Restore defaults?";
        about_text = sysmenu_defaults_text;
        confirm = true;
        force = true;
    }
}

static bool op_enabled(uint16_t id) {
    if (meas_row(id) >= 0) return true;
    if (id == UI_CH1_FINE || id == UI_CH2_FINE) return scope_can_fine();
    if (ser_row(id)) return ser_enabled(id);
    if (i2c_row(id)) return i2c_enabled(id);
    if (id == UI_DISP_INTERP) return scope_can_sinc();  // a case more made the switch a table, 0.3 KB larger
    if (id == UI_DISP_THIN) return scope_can_thin();
    switch (id) {
    case UI_TRIG_LEVEL: case UI_TRIG_COUPLING: return op_get(UI_TRIG_SOURCE) != 2;  // Gen has neither
    case UI_TRGOUT: case UI_TRGOUT_INVERT: return true;
    case UI_TRGOUT_SIGNAL: return trigout() == TRIGOUT_COMP;
    case UI_TRGOUT_WIDTH: return trigout() != TRIGOUT_COMP || !trigout_wave();
    case UI_TRGOUT_LEVEL: return trigout() != TRIGOUT_COMP;
    case UI_CH2_ON: case UI_CH1_VDIV: case UI_CH2_VDIV: case UI_TB_SCALE: case UI_TRIG_EDGE:
    case UI_TRIG_SWEEP: case UI_TRIG_SAVE: case UI_DISP_READOUTS: case UI_SYS_BRIGHTNESS: case UI_SYS_ABOUT:
    case UI_GEN_OUTPUT: case UI_SYS_DIM: case UI_SYS_AUTOOFF: case UI_SYS_DEFAULTS: case UI_SYS_WAKE: case UI_SYS_SCHEME:
    case UI_GEN_AMP: case UI_GEN_OFFSET: case UI_GEN_SHAPE: case UI_DEC_PROTO:
        return true;
    case UI_GEN_LOAD: return !gen_levels_fixed();
    case UI_GEN_WAVE: return gen_shape_now() == GEN_ARB;
    case UI_GEN_FREQ: return gen_shape_now() != GEN_TIMED;  // its times are set on the generator screen
#ifdef BOARD_HDS242S_V12
    case UI_DEC_DIAG: return decode_proto() == DECODE_MODBUS;
#endif
    case UI_DEC_VIEW: case UI_DEC_LOG: return decode_proto() != DECODE_OFF;
#ifdef BOARD_HDS242S_V12
    case UI_FFT_SHOW: case UI_FFT_WINDOW: case UI_FFT_POINTS: case UI_FFT_UNIT: case UI_FFT_MARKER: return true;
    case UI_FFT_SOURCE: return ch2_on() || fft_app_get(FFT_F_SOURCE) == 1;
    case UI_FFT_REF: return fft_app_get(FFT_F_UNIT) == 0;
    case UI_FFT_RANGE: return fft_app_get(FFT_F_UNIT) == 1;
    case UI_XY_MODE: return true;
    case UI_XY_FREQ: case UI_XY_RES: return xy_app_get(XY_F_MODE) == XY_TESTER;
#endif
    case UI_DEC_SOURCE: return decode_proto() != DECODE_OFF && (!decode_has_input(decode_proto()) || decode_rx());
    case UI_DEC_INPUT: return decode_has_input(decode_proto());
    case UI_DEC_BAUD: return decode_has_baud(decode_proto()) && decode_proto() != DECODE_CAN;
    case UI_DEC_BITRATE: return decode_proto() == DECODE_CAN;
    case UI_DEC_RADIX: return decode_is_uart(decode_proto());
    case UI_TRIG_SOURCE: return ch2_on() || scope_can_trgout();
    case UI_MEAS_SOURCE: return ch2_on();
    case UI_CH1_PROBE: case UI_CH2_PROBE: case UI_DISP_CURSORS: case UI_AN_HOME: case UI_AN_LEVEL50: case UI_AN_AUTOSET:
    case UI_SYS_SELFCAL: case UI_SYS_TRIMS: case UI_SYS_TRIMRESET: case UI_SYS_FPGA: return true;
    case UI_CH1_COUPLING: case UI_CH2_COUPLING: case UI_CH1_BWLIMIT: case UI_CH2_BWLIMIT: case UI_DISP_GRID:
    case UI_SYS_BEEP: case UI_TB_MODE: case UI_TB_TREF: case UI_ACQ_MODE: case UI_MEAS_SPAN: return true;
    case UI_TB_POS: return !scope_hoff_rolling();  // stock ignores the offset while rolling
    case UI_TB_FINE: return scope_can_fine();
    case UI_TRIG_KIND: case UI_TRIG_LEVEL2: case UI_TRIG_WHEN: case UI_TRIG_HOLD: case UI_TRIG_NTH:
    case UI_TRIG_NOISE: return true;
    case UI_TRIG_TLOW: case UI_TRIG_TUP: {  // Greater takes the lower limit, Less the upper, Any neither
        struct scope_trigger t;
        scope_trigger(&t);
        if (!scope_trig_kind_timed(t.kind)) return id == UI_TRIG_TLOW;  // Timeout's time, the Nth edge's idle time
        if (t.when == SCOPE_WHEN_INSIDE || t.when == SCOPE_WHEN_OUTSIDE) return true;
        return t.when == (id == UI_TRIG_TLOW ? SCOPE_WHEN_GREATER : SCOPE_WHEN_LESS);
    }
    case UI_ACQ_AVG: return scope_acq() == SCOPE_ACQ_AVG;
    case UI_ACQ_SEGS: return true;
    case UI_ACQ_SEG_SHOW: {  // stopped with some held
        struct scope_segs s;
        scope_segs(&s);
        return s.shown != 0;
    }
    case UI_DISP_PERSIST: return scope_can_persist();  // an older image of ours shows the row muted
    case UI_DISP_CLEAR: return scope_can_clear();
    case UI_REF_SOURCE: return ch2_on() || refs_app_source() == 2;
    case UI_REF_SLOT: case UI_REF_SAVE: return true;
    case UI_TRIG_FORCE: {  // stock writes nothing while stopped
        struct scope_info si;
        scope_info(&si);
        return si.running;
    }
    case UI_REF_CLEAR: return refs_valid(ref_slot);
    case UI_REF_SHOW1: case UI_REF_SHOW1 + 1: case UI_REF_SHOW1 + 2: case UI_REF_SHOW1 + 3: return refs_valid(id - UI_REF_SHOW1);
    case UI_CH1_POS: case UI_CH2_POS: {  // stopped, stock's stored record wouldn't follow (6E/6F not decoded)
        struct scope_info si;
        scope_info(&si);
        return si.running || scope_can_zoom();
    }
    default: return false;  // not in image 3 yet: shown with its fixed value, muted
    }
}

// The trigger levels move in whole counts (25 a division of the channel's range): one at the probe tip, in mV; times by
// the trigger's sample
static int32_t op_quantum(uint16_t id) {
    if (id == UI_TRGOUT_WIDTH) return 8;
    if (id == UI_TRIG_TLOW || id == UI_TRIG_TUP || id == UI_TRIG_HOLD) return (int32_t)scope_trig_step_ns();
    if (id != UI_TRIG_LEVEL && id != UI_TRIG_LEVEL2) return 0;
    struct scope_trigger t;
    struct scope_channel c;
    scope_trigger(&t);
    scope_channel(t.source, &c);
    uint32_t q = (scope_range_mv(c.range) * c.probe + 12U) / 25U;
    return q ? (int32_t)q : 1;
}

// Scale at a fine timebase, V/div at a fine one: its own name, as no row of the list has it
static const char *op_text(uint16_t id) {
    struct scope_info si;
    if (id == UI_CH1_VDIV || id == UI_CH2_VDIV) {
        struct scope_channel c;
        scope_channel(ch_of(id), &c);
        return sk_vdiv_fine(&c) ? sk_vdiv_name(&c) : NULL;
    }
    if (ser_row(id)) return ser_text(id);
    if (i2c_row(id)) return i2c_text(id);
    if (id != UI_TB_SCALE) return NULL;
    scope_info(&si);
    return timebase_is_fine(si.timebase) ? sk_timebase_name(si.timebase) : NULL;
}

static const ui_menu_ops_t ops = {op_get, op_set, op_action, op_enabled, op_quantum, op_text};

// ---- view ----

// 5 significant digits with Hz, kHz or MHz: "1.0000kHz", "25.000MHz" (the clock's accuracy, not the count's, limits it)
static void counter_text(char *o, const struct scope_meas *m) {
    static const char *const units[] = {"Hz", "kHz", "MHz"};
    double hz;
    if (!oscfmt_gate_hz(m, &hz)) {
        strcpy(o, "----");
        return;
    }
    int u = hz >= 1e6 ? 2 : hz >= 1e3 ? 1 : 0;
    double x = u == 2 ? hz / 1e6 : u == 1 ? hz / 1e3 : hz;
    uint8_t dec = x >= 100 ? 2 : x >= 10 ? 3 : 4;
    int32_t n = (int32_t)(x * (dec == 2 ? 1e2 : dec == 3 ? 1e3 : 1e4) + 0.5);
    if (n >= 100000) {  // rounded up to the next decade: 9.99996 -> 10.000, 999.996 Hz -> 1.0000kHz
        n = 10000;
        if (dec > 2) dec--;
        else if (u < 2) dec = 4, u++;
    }
    strcat(ui_fmt_fixed(o, n, dec), units[u]);
}

bool scope_ui_span_record(void) { return span_record; }

SLOW void scope_ui_set_span_record(bool on) {
    span_record = on;
    rec.ok = false;
    last_meas = 0;
    force = true;
}

// The stopped record's voltages, whole at any length, read when the stop, channel, V/div or probe changed and the
// record buffer is free
static bool record_now(void) {
    struct scope_info si;
    scope_info(&si);
    if (!span_record || si.running) return false;
    struct scope_channel c;
    scope_channel(meas_ch, &c);
    uint32_t key = si.stops << 16 ^ (uint32_t)meas_ch << 12 ^ (uint32_t)c.range << 4 ^ c.probe;
    bool same = rec.ok && rec.key == key;
    if (same || !res_record_may_read()) return same;
    struct scope_window w;
    scope_window(&w);
    c.range = c.rec_range;  // the record's
    rec.ok = w.len && deep_measure(meas_ch, 0, w.len, 1.0f, (float)sk_range_tip_mv(&c) / 1000.0f, c.rec_pos, &rec.w);
    rec.key = key;
    return rec.ok;
}

// Max, min, pk-pk, amplitude, mean and RMS from the record; false for the other items (they keep the FPGA's)
static bool record_item(enum oscfmt_item item, double *v, char *flag) {
    static const int8_t idx[] = {[OSCFMT_MAX] = 6, [OSCFMT_MIN] = 5, [OSCFMT_PKPK] = 1, [OSCFMT_VAMP] = 12, [OSCFMT_AVERAGE] = 4, [OSCFMT_RMS] = 2};
    if ((unsigned)item >= sizeof idx || !idx[item]) return false;
    *v = rec.w.v[idx[item]];
    if (item == OSCFMT_VAMP && __builtin_isnan(*v)) *v = rec.w.v[1];  // under 4 counts of swing no top or base: the pk-pk
    *flag = rec.w.clipped && item != OSCFMT_AVERAGE && item != OSCFMT_RMS ? '>' : 0;
    return true;
}

// A space between the number and its unit, easier to read in the small font: "250.0Hz" -> "250.0 Hz"
static void unit_space(char *o) {
    char *p = o;
    while (*p == '~' || *p == '<' || *p == '>' || *p == '-' || *p == '.' || (*p >= '0' && *p <= '9')) p++;
    if (p == o || !*p) return;  // "----" stays
    memmove(p + 1, p, strlen(p) + 1);
    *p = ' ';
}

// Both panels: CH1 and CH2 while CH2 is on (else CH1 alone)
static bool both_shown(void) { return meas_both && ch2_on(); }

static void measure_channel(int ch, char text[MEAS_N][14], bool from_record) {
    struct scope_meas m;
    scope_measure(ch, &m);
    for (unsigned i = 0; i < MEAS_N; i++) {
        double v;
        char flag, *o = text[i];
        if (!(meas_on >> i & 1U)) continue;
        if (MEAS[i].id == UI_MEAS_COUNTER) {  // the gate counter at 5 digits, or nothing
            counter_text(o, &m);
        } else if (MEAS[i].item == OSCFMT_DUTY) {
            if (oscfmt_measure_value(OSCFMT_DUTY, &m, &v, &flag)) strcat(ui_fmt_fixed(o, (int32_t)(v * 10 + 0.5), 1), "%");
            else strcpy(o, "----");
        } else if (!(from_record && record_item(MEAS[i].item, &v, &flag)) && !oscfmt_measure_value(MEAS[i].item, &m, &v, &flag)) {
            strcpy(o, "----");
        } else {
            if (flag) *o++ = flag;
            else if ((MEAS[i].item == OSCFMT_FREQ || MEAS[i].item == OSCFMT_PERIOD) && oscfmt_freq_unsure(&m)) *o++ = '~';  // counter and screen disagree, or no majority
            ui_fmt_si(o, (float)(MEAS[i].unit[0] == 's' ? v * 1e-12 : v), MEAS[i].unit);  // times come in picoseconds
        }
        unit_space(text[i]);
    }
}

static void measure_refresh(void) {
    if (meas_ch == 2 && !ch2_on()) meas_ch = 1;
    if (both_shown()) {  // the screen's values: a record read per channel would hold the buffer twice as long
        rec.shown = false;
        measure_channel(1, meas_text[0], false);
        measure_channel(2, meas_text[1], false);
        return;
    }
    bool from_record = rec.shown = record_now();
    measure_channel(meas_ch, meas_text[0], from_record);
}

static void copy(char *dst, size_t n, const char *src) {
    size_t i = 0;
    for (; src[i] && i + 1 < n; i++) dst[i] = src[i];
    dst[i] = 0;
}

// A, B and C joined, cut to N; A may be DST
static void cat3(char *dst, size_t n, const char *a, const char *b, const char *c) {
    char t[32];
    size_t o = 0;
    for (const char *const *p = (const char *const[]){a, b, c, 0}; *p; p++) {
        for (const char *s = *p; *s && o + 1 < sizeof t; s++) t[o++] = *s;
    }
    t[o] = 0;
    copy(dst, n, t);
}

static void fill_table(ui_scope_view_t *v, const struct decode_status *s);

// The decode strip from the last capture: a tag (protocol and baud, or why nothing decoded) and the frames
static void fill_decode(ui_scope_view_t *v, bool live) {
    enum decode_proto p = decode_proto();
    if (p == DECODE_OFF) return;
    struct decode_status s;
    decode_status(&s);
    static const char *const protos[] = {"", "UART", "I2C", "SPI", "RS-232", "RS-485", "LIN", "CAN", "Modbus", "1-Wire", "MDIO", "IR", "WS2812"};
    static const char *const why[] = {"", "", " no signal", " timeout", " too slow", " busy"};
    char *o = v->decode;
    for (const char *t = protos[p]; *t; t++) *o++ = *t;
    if (s.proto == p && s.state != DECODE_OK && s.state != DECODE_NONE) {
        for (const char *t = why[s.state]; *t; t++) *o++ = *t;
    } else if (decode_has_baud(p) && s.proto == p && s.baud) {
        *o++ = ' ';
        if (p != DECODE_CAN) {
            ui_fmt_fixed(o, (int32_t)s.baud, 0);
        } else {  // as the Bit rate menu: "500k", "83.333k", "1M"
            bool mega = s.baud >= 1000000U;
            ui_fmt_fixed(o, (int32_t)(mega ? s.baud / 1000U : s.baud), 3);
            while (*o) o++;
            while (o[-1] == '0') o--;
            if (o[-1] == '.') o--;
            *o++ = mega ? 'M' : 'k';
            for (const char *t = s.inverted ? " inv" : ""; *t; t++) *o++ = *t;  // the leads swapped, or CANH alone
            *o = 0;
        }
    }
    char rec[12];
    dlog_app_text(rec, sizeof rec);
    if (rec[0]) {  // "REC 1234": frames kept so far
        size_t at = strlen(v->decode);
        if (at + 1U + strlen(rec) < sizeof v->decode) {
            v->decode[at] = ' ';
            strcpy(v->decode + at + 1U, rec);
        }
    }
    v->dec_colour = ui_channel_colour(decode_has_input(p) && !decode_rx() ? 1 : decode_source());  // CH1 - CH2: CH1's
    if (dec_table) {
        fill_table(v, &s);
        return;
    }
    if (s.proto != p || s.state != DECODE_OK) return;
    struct dec_label l[UI_SCOPE_LABELS];
    unsigned n = decode_labels(l, UI_SCOPE_LABELS);
    // Running, the capture is another acquisition than the drawn one (its trigger may sit on another edge of
    // the pattern), so boxes can't be placed: list the frames in order. Stopped, the record is the drawn one.
    unsigned nl = 0;
    int list = ui_scope_dec_first(v->decode);
    if (list < LIST_X0) list = LIST_X0;
    for (unsigned i = 0; i < n; i++) {
        ui_dec_label_t *d = &v->labels[nl];
        decode_label_text(d->text, sizeof d->text, &l[i], p);
        if (live) {
            int w = gfx_text_width(d->text, &font_small) + 2;
            if (w < LIST_W) w = LIST_W;
            if (list + w > 300) break;
            d->x0 = (int16_t)list;
            d->x1 = (int16_t)(list + w - 1);
            list += w + LIST_GAP;
        } else {
            d->x0 = (int16_t)l[i].x0;
            d->x1 = (int16_t)l[i].x1;
            // An I2C address in a box too narrow for its R or W: the address alone
            if (p == DECODE_I2C && gfx_text_width(d->text, &font_small) + 2 > d->x1 - d->x0 + 1) d->text[2] = 0;
        }
        nl++;
        d->error = (l[i].flags & (DEC_F_FRAMING | DEC_F_PARITY)) != 0;
    }
    v->nlabels = (uint8_t)nl;
}

// The table view's rows from DEC_TOP: number, time from the trigger (the record's start in roll mode), DEC:DATA?'s text
static void fill_table(ui_scope_view_t *v, const struct decode_status *s) {
    const struct dec_item *it;
    unsigned n = decode_items(&it);
    v->dec_table = true;
    if (s->state != DECODE_OK) return;
    if (!n) {
        copy(v->dec_count, sizeof v->dec_count, "no frames");
        return;
    }
    unsigned last = n > UI_DEC_ROWS ? n - UI_DEC_ROWS : 0;
    if (dec_top > last) dec_top = last;
    float rate = (float)s->rate_hz, span = rate > 0 ? (float)s->len / rate : 0, scale = 1e6f;
    v->dec_unit = "us";
    if (span >= 10.0f) {
        v->dec_unit = "s";
        scale = 1.0f;
    } else if (span >= 0.01f) {
        v->dec_unit = "ms";
        scale = 1e3f;
    }
    v->dec_from_start = !s->trig_known;
    int32_t t0 = s->trig_known ? s->trig : 0;
    for (unsigned i = 0; i < UI_DEC_ROWS && dec_top + i < n; i++) {
        const struct dec_item *d = &it[dec_top + i];
        ui_dec_row_t *r = &v->dec_rows[i];
        ui_fmt_fixed(r->num, (int32_t)(dec_top + i + 1), 0);
        if (rate > 0) {
            float hundredths = (float)((int32_t)d->start - t0) / rate * scale * 100.0f;
            ui_fmt_fixed(r->time, (int32_t)(hundredths < 0 ? hundredths - 0.5f : hundredths + 0.5f), 2);
        }
        decode_item_text(r->data, sizeof r->data, d, s->proto);
        if (decode_is_uart(s->proto)) r->ascii = d->value >= 0x20 && d->value < 0x7F ? (char)d->value : '.';
        r->error = (d->flags & (DEC_F_FRAMING | DEC_F_PARITY)) != 0 || (s->proto == DECODE_I2C && !(d->flags & DEC_F_ACK));
        v->dec_nrows = (uint8_t)(i + 1);
    }
    char *o = v->dec_count;  // "21-34 of 120": at most 15 bytes
    ui_fmt_fixed(o, (int32_t)dec_top + 1, 0);
    o += strlen(o);
    *o++ = '-';
    ui_fmt_fixed(o, (int32_t)(dec_top + v->dec_nrows), 0);
    o += strlen(o);
    memcpy(o, " of ", 4);
    ui_fmt_fixed(o + 4, (int32_t)n, 0);
}

// Table view: Up/Down a row, Left/Right a page (held: faster); the frames past the last row are clamped in the fill
static bool table_key(int key, unsigned rep) {
    if (!dec_table || decode_proto() == DECODE_OFF) return false;
    unsigned step = key == KEY_UP || key == KEY_DOWN ? sk_step(rep) : UI_DEC_ROWS;
    if (key == KEY_UP || key == KEY_LEFT) dec_top = dec_top > step ? dec_top - step : 0;
    else if (key == KEY_DOWN || key == KEY_RIGHT) dec_top += step;
    else return false;
    return true;
}

bool scope_ui_dec_table(void) { return dec_table; }
void scope_ui_set_dec_table(bool on) {
    dec_table = on;
    dec_top = 0;
    force = true;
}

// The rate as shown (owner, 2026-12-20): whole from 10 up, unless an exact half (62.5M); one decimal below 10 (9.6M, 2M)
static float shown_rate(float hz) {
    float u = hz >= 1e6f ? 1e6f : hz >= 1e3f ? 1e3f : 1.0f, x = hz / u, h = (float)(uint32_t)(2.0f * x + 0.5f) / 2.0f;
    if (x < 10.0f) return (float)(uint32_t)(10.0f * x + 0.5f) / 10.0f * u;
    return (h - x < 1e-3f * x && x - h < 1e-3f * x ? h : (float)(uint32_t)(x + 0.5f)) * u;
}

// The top bar's sample rate and record map, of the acquisition the FPGA runs, placed as its trace (scope_display)
static void record_view(ui_scope_view_t *v, const struct scope_display *d) {
    ui_fmt_si_short(v->rate, shown_rate(d->rate_hz), "S/s");
    if (!d->map_len || d->map_len > 2U * UINT16_MAX) return;
    unsigned s = d->map_len > UINT16_MAX;  // a Single's 65536: in pairs, the map draws proportions
    v->map_len = (uint16_t)(d->map_len >> s);
    v->map_trig = d->map_trig >> s;
    v->map_start = d->map_start >> s;
    v->map_span = d->map_span >> s;
}

// "1.234us", "12.3456ms", "3.210987s": a time between triggers
SLOW static void seg_time(char *o, int64_t t64) {
    int64_t ns = (t64 + 32) >> 6;
    if (ns < 1000000) strcat(ui_fmt_fixed(o, (int32_t)ns, 3), UI_MICRO "s");
    else if (ns < 1000000000) strcat(ui_fmt_fixed(o, (int32_t)((ns + 50) / 100), 4), "ms");
    else if (ns < 2000000000000) strcat(ui_fmt_fixed(o, (int32_t)((ns + 500) / 1000), 6), "s");
    else strcat(ui_fmt_fixed(o, ns < 2147483647000000 ? (int32_t)(ns / 1000000) : 2147483647, 3), "s");  // 24.8 days
}

// Running "12/25", then "25 of 4120"; stopped "7/25  12.3456ms  +43.210us": after the oldest and the one before
SLOW static void fill_segments(ui_scope_view_t *v) {
    struct scope_segs s;
    scope_segs(&s);
    if (!s.n) return;
    char num[24], t[16];
    ui_fmt_fixed(num, s.shown ? s.shown : s.held, 0);
    bool past = !s.shown && s.total > s.n;
    ui_fmt_fixed(t, past ? (int32_t)(s.total & 0x7FFFFFFFU) : s.shown ? s.held : s.n, 0);
    cat3(v->seg, sizeof v->seg, num, past ? " of " : "/", t);
    int64_t at, was;
    if (!s.shown || !scope_segment_time(s.shown, &at)) return;
    seg_time(t, at);
    cat3(v->seg, sizeof v->seg, v->seg, "  ", t);
    if (s.shown < 2 || !scope_segment_time(s.shown - 1U, &was)) return;
    seg_time(t, at - was);
    cat3(num, sizeof num, "  +", t, "");
    strncat(v->seg, num, sizeof v->seg - strlen(v->seg) - 1U);
}

#ifdef BOARD_HDS242S_V12
static bool fft_keys(void) { return fft_focus && fft_app_get(FFT_F_SHOW); }

// The FFT view's readouts and column heights from fft_app.c
static void fft_level_text(char *o, const struct fft_info *i, float db, float volts) {
    if (i->db) {
        int32_t t = (int32_t)(db * 10.0f + (db < 0 ? -0.5f : 0.5f));
        ui_fmt_fixed(o, t, 1);
        strcat(o, "dBV");
    } else {
        ui_fmt_si_short(o, volts, "V");
    }
}

static void fill_fft(ui_scope_view_t *v) {
    if (!fft_app_get(FFT_F_SHOW)) return;
    struct fft_info i;
    fft_app_info(&i);
    ui_fft_t *f = &v->fft;
    static const char *const wins[] = {"Hann", "Blackman", "Rect"};
    f->on = true;
    f->state = i.state == FFT_OK ? 1 : i.state == FFT_SLOW ? 2 : i.state == FFT_CH_OFF ? 3 : i.state == FFT_FAILED ? 4 : 0;
    f->ch = i.ch;
    f->manual = i.manual;
    if (f->state != 1) {
        v->fft.state = f->state;
        return;
    }
    memcpy(f->h, i.h, sizeof f->h);
    f->cur = i.cur;
    char *o = f->tag;
    ui_fmt_fixed(o, i.n, 0);
    strcat(o, " ");
    strcat(o, wins[i.win < 3U ? i.win : 0U]);
    o = f->marker;
    ui_fmt_si_short(o, i.cur_hz, "Hz");
    strcat(o, " ");
    fft_level_text(o + strlen(o), &i, i.cur_db, i.cur_v);
    if (i.db) {
        int32_t t = (int32_t)i.top;
        ui_fmt_fixed(f->top, t, 0);
        if (t > 0) {
            memmove(f->top + 1, f->top, strlen(f->top) + 1);
            f->top[0] = '+';
        }
        strcat(f->top, "dBV");
        strcpy(f->step, "10dB/div");
    } else {
        ui_fmt_si_short(f->top, i.top, "V");
        ui_fmt_si_short(f->step, i.top / 7.0f, "V");
        strcat(f->step, "/div");
    }
    for (int k = 0; k < 5; k++) ui_fmt_si_short(f->axis[k], i.rate_hz * 0.5f * (float)k / 4.0f, "Hz");
}
#endif

#ifdef BOARD_HDS242S_V12
static void fill_xy(ui_scope_view_t *v) {
    if (xy_app_get(XY_F_MODE) == XY_OFF) return;
    struct xy_info i;
    xy_app_info(&i);
    ui_xy_t *p = &v->xy;
    p->on = true;
    p->tester = i.mode == XY_TESTER;
    p->state = i.state == XY_OK ? 1 : i.state == XY_SLOW ? 2 : i.state == XY_CH_OFF ? 3 : i.state == XY_FAILED ? 4 : 0;
    p->bits = i.bits;
    p->seq = xy_app_rev();
    if (!p->tester) {
        strcpy(p->head, "X-Y  X: CH1  Y: CH2");
        return;
    }
    static const char *const freqs[] = {"50Hz", "500Hz", "5kHz"};
    static const char *const res[] = {"100" UI_OHM, "1k" UI_OHM, "2k" UI_OHM, "10k" UI_OHM, "100k" UI_OHM};
    cat3(p->head, sizeof p->head, freqs[i.freq % XY_FREQS], "  R ", res[i.res % XY_RESISTORS]);
    if (p->state != 1) return;
    char *o = p->scale;
    ui_fmt_si_short(o, i.v_div, "V");
    strcat(o, " ");
    ui_fmt_si_short(o + strlen(o), i.i_div, "A");
    strcat(o, "/div");
    const struct xy_result *r = &i.part;
    o = p->value;
    switch (r->part) {
    case XY_PART_OPEN: strcpy(o, "Open"); break;
    case XY_PART_SHORT: strcpy(o, "Short"); break;
    case XY_PART_R: strcpy(o, "R "), ui_fmt_si_short(o + 2, r->r, UI_OHM); break;
    case XY_PART_C: strcpy(o, "C "), ui_fmt_si_short(o + 2, r->c, "F"); break;
    case XY_PART_L: strcpy(o, "L "), ui_fmt_si_short(o + 2, r->l, "H"); break;
    case XY_PART_RC: case XY_PART_RL:
        strcpy(o, "R ");
        ui_fmt_si_short(o + 2, r->r, UI_OHM);
        strcat(o, r->part == XY_PART_RC ? "  C " : "  L ");
        ui_fmt_si_short(o + strlen(o), r->part == XY_PART_RC ? r->c : r->l, r->part == XY_PART_RC ? "F" : "H");
        break;
    case XY_PART_DIODE:
        strcpy(o, "Diode");
        if (r->vf_pos != 0) strcat(o, "  "), ui_fmt_si_short(o + strlen(o), r->vf_pos, "V");
        if (r->vf_neg != 0) strcat(o, "  "), ui_fmt_si_short(o + strlen(o), r->vf_neg, "V");
        break;
    default: strcpy(o, "Check the wiring"); break;
    }
}
#endif

static void fill(ui_scope_view_t *v) {
    struct scope_info si;
    struct scope_trigger t;
    struct scope_channel c[2];
    scope_info(&si);
    scope_trigger(&t);
    scope_channel(1, &c[0]);
    scope_channel(2, &c[1]);
    char toast_keep[sizeof v->toast];
    const char *msg = v->msg_title;
    const ui_key_t *msg_keys = v->msg_keys;
    memcpy(toast_keep, v->toast, sizeof toast_keep);
    memset(v, 0, sizeof *v);
    memcpy(v->toast, toast_keep, sizeof toast_keep);
    v->cards = cards_on;
    v->msg_title = msg;
    v->msg_keys = msg ? msg_keys : 0;
    v->msg_text = msg ? about_text : 0;
    v->msg_confirm = msg && confirm;
    if (autoset_active()) {
        copy(v->prog_title, sizeof v->prog_title, "Auto Setup");
        v->prog_hint = "AUTO or Back cancels";
        v->progress = (int16_t)autoset_progress();
    } else if (selfcal_active()) {
        copy(v->prog_title, sizeof v->prog_title, selfcal_title());
        v->prog_hint = "Back cancels";
        v->progress = (int16_t)selfcal_progress();
    } else if (gateware_ui_writing()) {
        struct gwi_status g;
        gwi_status(&g);
        copy(v->prog_title, sizeof v->prog_title, "Writing the FPGA image");
        v->prog_hint = "Leave the scope on";
        v->progress = (int16_t)g.permille;
    }

    v->running = si.running;
    static const char *const states[] = {"STOP", "AUTO", "TRIG", "WAIT"};
    v->state = si.running ? states[si.state] : "STOP";
    const char *tb = scope_timebase_name();  // "5.0us" -> "5.0µs"
    for (size_t i = 0, o = 0; tb[i] && o + 1 < sizeof v->timebase; i++, o++) {
        v->timebase[o] = tb[i] == 'u' ? UI_MICRO[0] : tb[i];
    }
    v->trig_ch = t.source;
    v->trig_gen = t.gen;
    const struct scope_channel *src = &c[t.source == 2 ? 1 : 0];
    v->trig_y = (int16_t)(level_rows(t.level_uv, src) + src->pos);
    trig_rows();  // a kind set over SCPI or by the settings
    v->trig_kind = (uint8_t)t.kind;
    v->trig_two = scope_trig_two_levels();
    v->trig_y2 = v->trig_two ? (int16_t)(level_rows(t.level2_uv, src) + src->pos) : 0;
    struct scope_display d;
    scope_display(&d);  // the trigger point, the map and the cursors' scale as the FPGA draws the trace
    v->trig_x = (int16_t)(d.trig_x < -400 ? -400 : d.trig_x > 400 ? 400 : d.trig_x);
    v->trig_hidden = scope_hoff_rolling();
    v->battery = battery_percent();
    v->battery_low = powermgr_battery_low();
    v->battery_charging = battery_charging();
    v->usb = usb_configured();
    v->ble = uart_scpi_host_recent(board_millis());
    v->gen = gen_is_on();
    record_view(v, &d);
    for (int i = 0; i < 2; i++) {
        v->ch[i].on = c[i].on;
        copy(v->ch[i].vdiv, sizeof v->ch[i].vdiv, sk_vdiv_name(&c[i]));
        v->ch[i].coupling = ui_input_names[c[i].input <= SCOPE_IN_GND ? c[i].input : 0];
        v->ch[i].probe = ui_probe_names[sk_probe_idx(&c[i])];
        v->ch[i].pos = c[i].pos;
    }
    v->cal_fb = (si.fallbacks & SCOPE_FB_RECORD) != 0;
    v->readouts = readouts;
    v->meas_both = both_shown();
    v->meas_ch = v->meas_both ? 1 : meas_ch;
    v->meas_record = rec.shown;
    unsigned max = v->meas_both ? UI_SCOPE_MEAS_BOTH : UI_SCOPE_MEAS;
    for (unsigned i = 0; i < MEAS_N && v->nmeas < max; i++) {
        if (meas_on >> i & 1U) {
            v->meas_name[v->nmeas] = MEAS[i].name;
            copy(v->meas_value[v->nmeas], sizeof v->meas_value[0], meas_text[0][i]);
            if (v->meas_both) copy(v->meas_value2[v->nmeas], sizeof v->meas_value2[0], meas_text[1][i]);
            v->nmeas++;
        }
    }
    // OpenOSC's cards: F1 the selected channel's V/div and the timebase, F2 its coupling and probe, F3 the source and
    // sweep, F4 Analyze (or the cursor line); F1 and F2 in the colour of the channel Up/Down moves, F3 the source's.
    // The trigger's edge, source and level are in the top bar; no channel scales there (owner, 2026-12-05).
    const struct sk_cursors *cu = sk_cursors();
    const struct scope_channel *sc = &c[sk_channel() == 2 ? 1 : 0];
    char ch_name[4] = {'C', 'H', (char)('0' + sk_channel()), 0};
    v->key_title[0] = sk_channel() == 2 ? "Scale CH2" : "Scale CH1";
    v->key_title[1] = "Position";
    v->key_title[2] = "Trigger";
    v->key_title[3] = cu->on ? "Cursor" : "Analyze";
    ui_scope_scale_value(v->key_value[0], sizeof v->key_value[0], sk_vdiv_name(sc), v->timebase);
    ui_scope_input_value(v->key_value[1], sizeof v->key_value[1], sk_channel(),
                         ui_input_names[sc->input <= SCOPE_IN_GND ? sc->input : 0], ui_probe_names[sk_probe_idx(sc)]);
    ch_name[2] = (char)('0' + t.source);
    cat3(v->key_value[2], sizeof v->key_value[2], t.gen ? "Gen" : ch_name, " ",
         scope_hoff_rolling() ? "Roll" : ui_sweep_names[t.sweep % 3]);  // the menu's words
    copy(v->key_value[3], sizeof v->key_value[3], cu->on ? sk_cursor_name() : "Menu");  // the line the arrows move
    v->trig_edge = t.edge;
    if (t.gen) copy(v->trig_level, sizeof v->trig_level, "Gen");
    else ui_scope_level_text(v->trig_level, t.level_uv);
    const char *warn = scope_kind_bus(t.kind) ? ser_warning(NULL) : NULL;
    if (warn) copy(v->trig_level, sizeof v->trig_level, warn);
    v->key_colour[0] = v->key_colour[1] = sk_channel() == 2 ? UI_CH2 : UI_CH1;
    v->key_colour[2] = t.gen ? UI_ACCENT : t.source == 2 ? UI_CH2 : UI_CH1;
    v->key_colour[3] = cu->on ? UI_PINK : 0;
    v->key_sel = (dec_table && decode_proto() != DECODE_OFF) || fft_keys() ? 0 : (uint8_t)(sk_focus() + 1);  // the arrows' owner
    v->gen_hz = (int32_t)(gen_out_freq() + 0.5);
    v->gen_mvpp = (int32_t)gen_amplitude_mv();
    v->gen_offset_mv = (int32_t)gen_offset_mv();
    fill_decode(v, si.running);
#ifdef BOARD_HDS242S_V12
    fill_fft(v);
    fill_xy(v);
#endif
    if (scope_can_segments()) fill_segments(v);
    v->refs = refs_app_mask();
    v->ref_sig = refs_signature();
    for (unsigned n = 0; n < UI_SCOPE_REFS; n++) refs_app_scale(n, &v->ref_gain[n], &v->ref_from[n], &v->ref_to[n]);
    refs_app_layer(v);
    if (cu->on) {  // the scale of the trace drawn: stock's stopped record keeps its own
        int k = meas_ch == 2 && c[1].on ? 1 : 0;
        v->cursors = true;
        v->cur_sel = cu->line % 3U;
        v->cur_axis = cu->line / 3U;
        v->cur_ch = (uint8_t)(k + 1);
        memcpy(v->cur_x, cu->x, sizeof cu->x);
        memcpy(v->cur_y, cu->y, sizeof cu->y);
        v->cur_s_per_col = d.s_per_col;
        v->cur_v_per_count = (float)sk_tip_uv(&c[k]) / (1e6f * COUNTS_PER_DIV);
    }
}

static void paint(void) {
#ifdef BOARD_HDS242S_V12
    if (mb_visible && !view.msg_title && !view.prog_title[0]) {
        mb_draw();
        return;
    }
#endif
    ui_scope_draw(&view, &menu);
#ifdef BOARD_HDS242S_V12
    if ((mb_active() || mb.state == MB_HOLD) && !ui_menu_is_open(&menu) && !view.msg_title) {
        const char *tag = mb.state == MB_RUN ? "MB RUN" : "MB HOLD";
        ui_tag(UI_GRID_X + UI_GRID_W - 10 - gfx_text_width(tag, &font_small), 22, 15, tag, &font_small,
               mb.state == MB_RUN ? UI_GREEN : UI_ACCENT, UI_BLACK);
    }
#endif
}

static void redraw(uint32_t now) {
    ui_time_begin(UI_TIME_SCOPE);
    frame_send(paint);
    ui_time_end(UI_TIME_SCOPE);
    shown = gfx_view_hash(&view, sizeof view);
    force = false;
    last_draw = now;
}

// The FPGA draws the frame and the grid's dots in palette entry CD: Grid off makes it black, the background (2026-12-01)
static void send_palette(void) { modes_send_palette(scope_ui_palette_cd()); }

uint16_t scope_ui_palette_cd(void) { return grid ? GFX_PALETTE_CD : 0; }
bool scope_ui_grid(void) { return grid; }

bool scope_ui_single_save(void) { return single_save; }

void scope_ui_set_single_save(bool on) {
    single_save = on;
    if (!on) save_due = false;
}

bool scope_ui_single_save_due(uint32_t now, uint32_t *since) {
    if (!save_due || (int32_t)(now - save_at) < 0) return false;
    *since = save_at;
    return true;
}

void scope_ui_single_save_clear(void) { save_due = false; }

void scope_ui_set_grid(bool on) {
    grid = on;
    if (modes_current() == MODE_SCOPE) send_palette();
    force = true;
}

SLOW void scope_ui_init(const char *version) {
    static bool keys_ready;  // the mode and the cursors stay as they were over a trip to the meter
    if (!keys_ready) sk_init();
    keys_ready = true;
    ui_trigout_offer(scope_can_trgout());
    ui_serial_offer(scope_can_serial(), scope_can_i2c());
    trig_rows_kind = 0xFE;
    ui_acq_offer(scope_can_hires(), scope_can_average(), scope_can_segments());
    ui_disp_offer(scope_can_clear());
    trig_rows();
    send_palette();
    ui_scope_ref_reader(refs_read);
    refs_app_layer_forget();
    sysmenu_init(version);
    measure_refresh();
    last_meas = 0;
    force = true;
}

// ---- the message box and toast, for selfcal_ui.c ----

SLOW void scope_ui_msg(const char *title, const char *text, const ui_key_t *keys) {
    view.msg_title = title;
    about_text = text;
    view.msg_keys = keys;
    confirm = false;
    force = true;
}

void scope_ui_msg_close(void) {
    view.msg_title = 0;
    view.msg_keys = 0;
    force = true;
}

void scope_ui_toast_clear(void) {
    view.toast[0] = 0;
    force = true;
}

bool scope_ui_setting_enabled(uint16_t id) { return op_enabled(id); }
void scope_ui_run_row(uint16_t id) { op_action(id); }

bool scope_ui_busy(void) { return autoset_active() || selfcal_active() || gateware_ui_writing(); }

// ANAL:ACT: Home view in its two halves (sk_home_view), Trigger 50 % and Single, each refused where the panel can't do it
SLOW bool scope_ui_analyze(enum scope_ui_action a) {
    struct scope_info si;
    char buf[40];
    scope_info(&si);
    switch (a) {
    case SCOPE_UI_CENTER:  // stopped, stock's stored record wouldn't follow (op_enabled's UI_CH1_POS)
        if (!si.running && !scope_can_zoom()) return false;
        scope_set_pos(1, 0);
        scope_set_pos(2, 0);
        break;
    case SCOPE_UI_RESET_PAN:
        if (scope_hoff_rolling()) return false;
        scope_hoff_home();
        break;
    case SCOPE_UI_LEVEL50: sk_level_50(buf, sizeof buf); break;
    case SCOPE_UI_SINGLE: scope_set_sweep(SCOPE_SWEEP_SINGLE); break;  // also starts the acquisition
    }
    force = true;
    return true;
}

// :SYSTem:TRIM:RUN: not under a prompt or Auto Setup; the menu closes
SLOW bool scope_ui_trim_start(enum selfcal_step step, uint32_t now) {
    if (box_open()) return false;
    menu.depth = 0;
#ifdef BOARD_HDS242S_V12
    xy_app_cancel();
#endif
    return selfcal_ui_start(step, now, false);
}

// ---- keys ----

// AUTO: starts Auto Setup, or cancels it while it runs (settings back as they were)
SLOW static void auto_toggle(uint32_t now) {
    if (autoset_active()) {
        autoset_cancel();
        toast("Auto Setup canceled", "", now);
    } else if (!scope_can_autoset()) {
        toast("No Auto Setup with this gateware yet", "", now);
        log_printf("auto setup: refused, this gateware's backend has no measurements yet");
    } else {
#ifdef BOARD_HDS242S_V12
        xy_app_cancel();  // not on the tester's borrowed settings
#endif
        autoset_start(now);
        view.toast[0] = 0;
    }
    force = true;
}

static void direct_key(int key, unsigned rep, uint32_t now) {
    struct scope_info si;
    struct scope_trigger t;
    char buf[40];
    if (table_key(key, rep)) {
        force = true;
        return;
    }
#ifdef BOARD_HDS242S_V12
    if (fft_keys() && fft_app_key(key, rep)) {
        force = true;
        return;
    }
    if (xy_app_get(XY_F_MODE) == XY_TESTER) {
        // Its arrows, Play (hold the curve) and F4 (the Analyze menu). Any other key leaves it first, everything
        // borrowed given back, and then does what it does; F1-F3 and Back only leave it
        if (xy_app_key(key)) {
            force = true;
            return;
        }
        if (key != KEY_PLAY && key != KEY_F4) {
            xy_app_cancel();
            force = true;
            if (key == KEY_BACK || (key >= KEY_F1 && key <= KEY_F3)) return;
        }
    }
    if (key >= KEY_F1 && key <= KEY_F3) fft_focus = false;  // the arrows go back to Scale, Position or Trigger
#endif
    if (sk_key(key, rep, now, buf, sizeof buf)) {
        if (buf[0]) toast(buf, "", now);
        force = true;
        return;
    }
    scope_info(&si);
    scope_trigger(&t);
    switch (key) {
    case KEY_F4: ui_menu_open(&menu, &ui_analyze_menu, &ops); break;  // with the cursors off
    case KEY_MEASURE: ui_menu_open(&menu, &ui_measure_menu, &ops); break;
    case KEY_SYSTEM: ui_menu_open(&menu, gen_present() ? &ui_settings_menu : &ui_settings_nogen_menu, &ops); break;
    case KEY_PLAY: scope_run(!si.running); break;
    case KEY_AUTO: auto_toggle(now); break;
    case KEY_CH12:
        scope_set_display(2, !ch2_on());  // the trace and its marker show it: no toast (owner, 2026-12-05)
        break;
    case KEY_HOR:
        scope_timebase_step();  // F1 shows it
        if (scope_timebase_waits()) toast("Timebase at Run", "", now);
        break;
    case KEY_TRIG:
        // Rising, falling, either where there is one: the top bar's edge shows it
        if (t.edge != SCOPE_EDGE_FALL || !scope_set_edge(SCOPE_EDGE_EITHER)) {
            scope_set_edge(t.edge == SCOPE_EDGE_RISE ? SCOPE_EDGE_FALL : SCOPE_EDGE_RISE);
        }
        break;
    case KEY_BACK:  // closes what is open: an Auto Setup, the decode table (Decode > View back to Strip), the cursors,
                    // else a toast
        if (autoset_active()) auto_toggle(now);
        else if (dec_table && decode_proto() != DECODE_OFF) scope_ui_set_dec_table(false);
#ifdef BOARD_HDS242S_V12
        else if (fft_app_get(FFT_F_SHOW)) fft_app_set(FFT_F_SHOW, 0), fft_focus = false;
        else if (xy_app_get(XY_F_MODE) != XY_OFF) xy_app_cancel();
#endif
        else if (sk_back(buf, sizeof buf)) toast(buf, "", now);
        else view.toast[0] = 0;
        break;
    default: return;
    }
    force = true;
}

void scope_ui_key(int key, uint32_t now) {
    cards_key(key, now);
    if (view.msg_title && selfcal_ui_shown()) {
        selfcal_ui_key(key, now);
        return;
    }
    if (view.msg_title && gateware_ui_shown()) {
        gateware_ui_key(key, now);
        return;
    }
    if (gateware_ui_writing()) return;  // the progress box: nothing to cancel, a cut leaves stock's image
    if (view.msg_title) {  // any key closes the message box; F1 confirms Restore defaults
        view.msg_title = 0;
        force = true;
        if (confirm && key == KEY_F1) {
            confirm = false;
            settings_defaults();
            menu.depth = 0;  // close the menu: its rows would show the old values for a moment
            toast("Defaults restored", "", now);
        }
        confirm = false;
        return;
    }
    if (selfcal_active()) {  // only Back, which puts everything back
        if (key == KEY_BACK) {
            selfcal_cancel();
            selfcal_ui_cancelled();
            toast("Self calibration canceled", "", now);
        }
        return;
    }
#ifdef BOARD_HDS242S_V12
    if (mb_visible) {
        mb_key(key);
        force = true;
        return;
    }
#endif
    if (autoset_active() && key != KEY_AUTO && key != KEY_BACK) return;  // the bar says what cancels it
    if (!ui_menu_is_open(&menu)) {
        direct_key(key, 0, now);
        return;
    }
    int r = ui_menu_key(&menu, key);
    if (r != UI_MENU_IGNORED) {
        force = true;
#ifdef BOARD_HDS242S_V12
        if (!ui_menu_is_open(&menu) && fft_app_get(FFT_F_SHOW)) fft_focus = true;  // closing the menu returns the arrows
#endif
        return;
    }
    switch (key) {  // keys the menu doesn't use keep their direct meaning
    case KEY_PLAY: case KEY_AUTO: case KEY_CH12: case KEY_HOR: case KEY_TRIG: case KEY_MEASURE: case KEY_SYSTEM:
        direct_key(key, 0, now);
        break;
    default: break;
    }
}

// A held arrow repeating: it steps the mode's value; in a menu only Up/Down and the number editor take it
void scope_ui_repeat(int key, unsigned n, uint32_t now) {
#ifdef BOARD_HDS242S_V12
    if (mb_visible) { mb_key(key); force = true; return; }
#endif
    cards_key(key, now);
    if (box_open()) return;
    if (!ui_menu_is_open(&menu)) {
        direct_key(key, n, now);
    } else if (menu.editing || key == KEY_UP || key == KEY_DOWN) {
        if (ui_menu_key(&menu, key) != UI_MENU_IGNORED) force = true;
    }
}

// F1-F4 or Play held (main.c): the tap that began the hold has already acted, and the hold takes it back
SLOW void scope_ui_hold(int key, uint32_t now) {
#ifdef BOARD_HDS242S_V12
    if (mb_visible) { return; }
#endif
    char buf[40];
    if (ui_menu_is_open(&menu) || box_open()) return;
    if (sk_hold(key, now, buf, sizeof buf)) {
        if (key == KEY_F4) ui_menu_open(&menu, &ui_analyze_menu, &ops);  // cursors on: F4 stepped them, now the menu
        else toast(buf, "", now);
        force = true;
    } else if (key == KEY_PLAY) {  // Run/Stop back, and the generator output the other way
        struct scope_info si;
        scope_info(&si);
        scope_run(!si.running || si.stopping);  // a Stop still waiting is taken back too
        if (gen_present()) {
            gen_output(!gen_is_on());
            toast(trigout() == TRIGOUT_GEN ? "Trigger out " : "Generator ", gen_is_on() ? "ON" : "OFF", now);
        }
        force = true;
    }
}

bool scope_ui_poll(uint32_t now) {
    if (view.msg_title && sysmenu_about_tick(about_text)) force = true;  // About's clock
    if (!box_open() && !ui_menu_is_open(&menu)) gateware_ui_poll();
    if (autoset_active()) {
        char buf[40];
        if (autoset_poll(now, buf, sizeof buf)) toast(buf, "", now);  // finished: the result
    }
    if (selfcal_active() && selfcal_poll(now)) selfcal_ui_finished(now);
    if (selfcal_active()) {  // its reads own the FPGA: no measurement, decode or screen readout meanwhile
        last_meas = now ? now : 1;
        last_decode = now ? now : 1;
    }
    struct scope_info si;
    scope_info(&si);
    if (si.stops != stops_seen && !si.running && !dec_running && !selfcal_active()) last_meas = last_decode = 0;
    stops_seen = si.stops;
    if (now - last_meas >= MEAS_MS || last_meas == 0) {
        measure_refresh();
        last_meas = now ? now : 1;
    }
    if (si.singles != singles_seen) {
        singles_seen = si.singles;
        if (single_save) {
            save_due = true;
            save_at = now + SINGLE_SAVE_MS;
        }
    }
    if (si.stopping != stop_wait_seen) {
        stop_wait_seen = si.stopping;
        if (si.stopping) stop_wait_toast(now);
    }
    if (si.running != dec_running) {  // run/stop: the record on screen changes; decode it now
        dec_running = si.running;
        last_decode = 0;
    }
#ifdef BOARD_HDS242S_V12
    // Not in the first seconds after power-on: with decode stored on, the first reads waited out the 1 s limit twice
    // (log at 1453 ms), as the FPGA gives no record yet
    bool decode_may = board_millis() >= DECODE_FROM_BOOT_MS;
#else
    bool decode_may = true;
#endif
    // Not while the attenuator relays switch: the record would straddle the switch, and on V12 every read started then
    // timed out (2 <-> 5 V/div with a 10x probe, 4 of 4, 2026-12-20)
    decode_may = decode_may && !scope_relay_pulsing();
    bool fast_decode = dlog_app_on();
#ifdef BOARD_HDS242S_V12
    fast_decode |= mb_active();
#endif
    // Nor while a capture over the shown record runs or a Stop waits for it, nor before a record newer than the last
    // setup can be in (the lease's wait): a read's restore restarts the capture, which then never completes
    if (decode_may && decode_proto() != DECODE_OFF && (now - last_decode >= (fast_decode ? 0U : decode_gap) || last_decode == 0) &&
        !si.stopping && !scope_busy_ms() && (!si.running || board_millis() - si.setup_ms >= scope_fresh_ms())) {
        uint32_t t0 = board_millis();
        decode_capture();  // the result (or why none) shows in the next fill
        // The 1 MB board: under stock's FPGA image a read waits about a record's length, so at least twice that stays free
        // before the next (the gap counts from its start) for the keys and the screen on slow timebases
        uint32_t took = board_millis() - t0;
        if (boardmap()->is_1m) decode_gap = DECODE_MS > 3U * took ? DECODE_MS : 3U * took;
        last_decode = now ? now : 1;
    }
#ifdef BOARD_HDS242S_V12
    fft_app_poll(now), xy_app_poll(now);
#endif
    if (view.toast[0] && (int32_t)(now - toast_until) >= 0) {
        view.toast[0] = 0;
    }
    // Not into view: fill() clears it (the cards never showed, 2026-12-05)
    if (cards_on && (now - cards_start >= CARDS_MS || box_open())) cards_on = false;
    unsigned draw_ms = DRAW_MS;
#ifdef BOARD_HDS242S_V12
    static bool was_visible;
    static enum mb_state prev_mb;
    if (mb_visible || was_visible || prev_mb != mb.state) force = true;
    was_visible = mb_visible;
    prev_mb = mb.state;
    if (mb_visible) draw_ms = 250;
#endif
    if (now - last_draw < (dlog_app_on() ? 500U : draw_ms) || (!force && now - last_check < CHECK_MS)) return false;
    last_check = now;
    ser_warn(now);
    fill(&view);
    if (!force && gfx_view_hash(&view, sizeof view) == shown) {
        return false;
    }
    redraw(now);
    return true;
}

uint32_t scope_ui_flush_us(void) { return frame_us(); }

void scope_ui_redraw(void) { force = true; }  // after an overlay drawn by someone else (power_ui.c)

void scope_ui_toast(const char *text, uint32_t now) { toast(text, "", now); }
// Free for a progress notice: no toast up, or the FPGA install's own (it changes with the percentage)
bool scope_ui_toast_free(uint32_t now) { return (int32_t)(now - toast_until) >= 0 || !strncmp(view.toast, "FPGA", 4); }

uint32_t scope_ui_state(void) { return ui_menu_state(&menu); }
