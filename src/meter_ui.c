#include "meter_ui.h"

#include <stdbool.h>
#include <string.h>

#include "battery.h"
#include "board.h"
#include "frame.h"
#include "keys.h"
#include "modes.h"
#include "log.h"
#include "logs_app.h"
#include "meter.h"
#include "powermgr.h"
#include "sysmenu.h"
#include "uart_scpi.h"
#include "ui/menu.h"
#include "ui/menu_scope.h"
#include "ui/meter_screen.h"
#include "ui_time.h"
#include "usb.h"

// SETTLING, FAILED and MISMATCH notes on the reading are off (owner, 2026-11-30: no use to the user); readings that would
// carry one are still left out of the statistics (meter.c, meterfmt.c). cmake -DMETER_NOTES=ON shows them again.
#ifndef METER_NOTES
#define METER_NOTES 0
#endif

#define DRAW_MS 50U           // at most 20 frames a second, as scope_ui.c
#define CHECK_MS 10U          // look for changes this often
#define SAMPLE_MS 20U         // the reading joins the trend's open column this often (columns: meterfmt.h spans)
#define TOAST_MS 1500U

static uint32_t toast_until;
static char toast[sizeof((ui_meter_view_t *)0)->toast];
static ui_meter_view_t view;
static uint64_t shown;  // gfx_view_hash of the view last drawn
static bool inited, force = true, debug, big = true;  // big: the view without the trend (default; CH1/2)
static uint32_t last_draw, last_check;
static ui_menu_t menu;  // Settings (System key)
static const ui_menu_ops_t menu_ops;

static struct meter_trend *trend;  // lent by meter_ui_enter() for the time on the meter screen
static uint32_t trend_at, trend_n;
static enum meter_func trend_func = METER_FUNC_COUNT;
static bool trend_rel;
static uint8_t span = METER_SPAN_DEFAULT;  // the trend's time span (meterfmt.h), kept over power-off

// The reading shown joins the trend every SAMPLE_MS (+inf for OL, NaN without a live reading), nothing while held; a
// column of the span's slice of time keeps its lowest and highest. A new function, relative or cleared statistics
// start the trend again.
static void trend_tick(uint32_t now) {
    if (now - trend_at < SAMPLE_MS) return;
    trend_at = now;
    struct meter_session s;
    meter_session(&s);
    if (s.func != trend_func || s.rel != trend_rel || s.n < trend_n) meterfmt_trend_reset(trend);
    trend_func = s.func;
    trend_rel = s.rel;
    trend_n = s.n;
    if (s.hold || s.held) return;
    bool live = s.have && meter_link() == METER_LINK_OK;
    meterfmt_trend_step(trend, now, meterfmt_span_column_ms(span), !live ? __builtin_nanf("") : s.ol ? __builtin_inff() : (float)s.shown);
}

// Ten display counts in base units: the trend's smallest vertical span, so noise in the last digit stays flat
static float trend_min_span(const struct meter_session *s) {
    if (!s->have || s->last.scale <= 0) return 0;
    double c = s->last.scale * 10;
    for (int i = 0; i < s->last.decimals; i++) c /= 10;
    return (float)c;
}

static void hex(char *out, uint32_t v, int digits) {
    for (int i = digits - 1; i >= 0; i--, v >>= 4) out[i] = "0123456789ABCDEF"[v & 0xF];
    out[digits] = 0;
}

static void frame_hex(char *out, const uint8_t *raw) {
    for (int i = 0; i < METER_FRAME_LEN; i++) {
        hex(out + 3 * i, raw[i], 2);
        out[3 * i + 2] = i + 1 < METER_FRAME_LEN ? ' ' : 0;
    }
}

static const char *link_name(enum meter_link l) {
    static const char *const names[] = {"STARTING", "LINK OK", "STALLED", "NO LINK"};
    return names[l];
}

static void copy(char *dst, size_t n, const char *src) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < n; i++) dst[i] = src[i];
    dst[i] = 0;
}

// Status-bar tag per enum meter_func
static const char *const tags[METER_FUNC_COUNT] = {
    "DC V", "AC V", "DC mV", "AC mV", "RES", "CONT", "DIODE", "CAP", "DC A", "AC A", "DC mA", "AC mA", "AC Hz",
};
static void eng(char *out, size_t n, double v, enum meter_base base) {
    char buf[24];
    meterfmt_eng(buf, sizeof buf, v, base);
    ui_meter_text(out, (int)n, buf);
}

// A statistic in the reading's unit and decimals (shown beside the digits, not repeated): the readings since a manual
// range change share one range, and after an autorange step they stay comparable at a glance
static void stat(char *out, size_t n, double value, const struct meter_session *s) {
    if (!s->n || !s->have || s->last.scale <= 0 || value != value) {
        copy(out, n, "----");
        return;
    }
    meterfmt_fixed(out, (int)n, value / s->last.scale, s->last.decimals);
}

// The voltage warning: its settings (Settings > Meter, SYST:DMM:CONT WARNING...) and its state, moved per U15 frame
static bool hv_on = true;
static struct meterfmt_hv hv_state = {false, METER_FUNC_COUNT + 1, 0};
static uint8_t hv_dc = METER_HV_DC, hv_ac = METER_HV_AC, hv_colour;
static uint8_t dbm_ref;  // Settings > Meter > dBm: 0 off, else meterfmt_dbm_ohms' index
static uint32_t hv_seq, fed_ms;  // fed_ms: when the last frame the session took arrived (the key light's blip)
static bool hv_shown;

// Once per frame the session took: one left out (a switch, the settle, a range change's first) keeps the state
static void hv_update(uint32_t now) {
    struct meter_decoded d;
    uint32_t seq = meter_fed(&d);
    if (!seq || seq == hv_seq) return;
    hv_seq = seq;
    fed_ms = now ? now : 1;
    if (meter_link() == METER_LINK_OK) meterfmt_hv_update(&hv_state, &d, hv_dc, hv_ac);  // stale: kept
}

static void fill(ui_meter_view_t *v, uint32_t now) {
    struct meter_reading r;
    struct meter_session s;
    struct meter_stats st;
    bool have = meter_latest(&r);
    meter_session(&s);
    meter_stats(&st);
    enum meter_func t = meter_target();
    memset(v, 0, sizeof *v);

    bool tf = t < METER_FUNC_COUNT;
    copy(v->func, sizeof v->func, !tf ? "?" : tags[t]);
    v->big = big;
    v->current = meter_is_current(t) || (have && meterfmt_is_current(r.d.func));  // either says current: band
    v->jack = meterfmt_jack(meter_is_current(t) ? t : have ? r.d.func : METER_FUNC_COUNT);
    v->have_frame = have;
    meter_ui_tick(now);  // also every loop pass (modes.c): the key light follows while the screen may not draw
    v->hv = hv_shown;  // the live frame: also while held or relative
    v->hv_colour = ui_warn_colour_ids[hv_colour < METER_HV_COLOURS ? hv_colour : 0];  // 0: red
    if (have) {
        v->autorange = r.d.autorange;
        v->ranged = meterfmt_has_ranges(r.d.func);
        if (r.d.range_label && r.d.range_label[0] != ' ') {
            ui_meter_text(v->range, sizeof v->range, r.d.range_label);
        }
        if (debug) frame_hex(v->frame_hex, r.raw);
    }
    v->hold = s.hold;
    v->rec = logs_app_meter_log();
    v->autohold = s.autohold;
    v->held = s.held;
    v->rel = s.rel;
    v->usb = usb_configured();
    v->ble = uart_scpi_host_recent(board_millis());
    v->link = (uint8_t)meter_link();
    v->battery = battery_percent();
    v->battery_low = powermgr_battery_low();
    v->battery_charging = battery_charging();
    if ((int32_t)(now - toast_until) < 0) copy(v->toast, sizeof v->toast, toast);

    enum meter_base base = meterfmt_func_base(s.func);
    v->have = s.have;
    v->ol = s.ol;
    if (s.have) {
        copy(v->reading, sizeof v->reading, s.text);
        ui_meter_text(v->unit, sizeof v->unit, s.last.unit);
        // AC V and mV as dBm (OpenOSC d733ac4), to 0.1 dB (about the meter's AC accuracy); not of a relative delta
        float dbm;
        unsigned ohms = meterfmt_dbm_ohms(dbm_ref);
        if (!s.ol && !s.rel && meterfmt_dbm(s.func, s.shown, ohms, &dbm)) {
            char b[24];
            meterfmt_fixed(b, sizeof b, (double)dbm, 1);
            size_t n = strlen(b);
            copy(b + n, sizeof b - n, ohms == 50 ? "dBm" : "dBm 600OHM");  // 50 ohm is dBm's usual reference; no space, as every unit
            ui_meter_text(v->dbm, sizeof v->dbm, b);
        }
    }
    v->bar = -1;
    if (s.have && s.func != METER_CONT && s.func != METER_DIODE) {  // no scale in those
        int p = s.ol ? 1000 : ui_meter_permille((float)s.shown, s.last.range_label);
        if (p >= 0) v->bar = (int16_t)((p + 2) / 5 * 5);  // steps of 5: a flickering last digit does not redraw
    }
    if (s.rel) eng(v->rel_ref, sizeof v->rel_ref, s.rel_ref, base);
#if METER_NOTES
    if (meter_failed()) {
        v->note = "FAILED";
        v->note_colour = UI_RED;
    } else if (meter_busy()) {
        v->note = "SETTLING";  // U15 switching relays: readings not valid yet
    } else if (have && r.d.func != t) {
        v->note = "MISMATCH";
    }
#endif
    stat(v->min, sizeof v->min, s.min, &s);
    stat(v->max, sizeof v->max, s.max, &s);
    stat(v->avg, sizeof v->avg, meterfmt_session_avg(&s), &s);
    v->n = s.n;
    v->bad = st.bad;
    v->debug = debug;
    if (debug) v->frames = st.frames;  // only then: it would redraw the screen on every frame
    const char *const base_units[] = {"V", "A", UI_OHM, "F", "Hz"};
    if (!big) {  // else not drawn: a trend change mustn't cause a redraw
        v->trend = (ui_trend_t){trend->lo, trend->hi, METER_TREND_N, trend->first, trend->n, METER_TREND_N,
                                trend_min_span(&s), base_units[base], meterfmt_span_name(span), UI_CH2};
        v->trend_seq = trend->seq;
    }

    // OpenOSC's groups (meterfmt_f_key): the unit over the group; the top bar names the function (owner, 2026-12-05)
    bool cur = meter_is_current(t), fq = meter_freq_enabled();
    v->key_title[0] = "V", v->key_title[1] = "Res/Cap", v->key_title[2] = "A", v->key_title[3] = cur ? "mA" : "mV";
    v->key_value[0] = fq ? "DC/AC/Hz" : "DC/AC";
    v->key_value[1] = UI_OHM_WIDE UI_SPEAKER UI_DIODE " F";
    v->key_value[2] = v->key_value[3] = "DC/AC";
    v->key_sel = (int8_t)(t == METER_DCV || t == METER_ACV || t == METER_FREQ ? 0
                          : t == METER_OHM || t == METER_CONT || t == METER_DIODE || t == METER_CAP ? 1
                          : t == METER_DCA || t == METER_ACA ? 2
                          : t == METER_DCMV || t == METER_ACMV || t == METER_DCMA || t == METER_ACMA ? 3 : -1);
}

void meter_ui_init(void) {
    modes_send_palette(GFX_PALETTE_CD);  // the toolkit's colours, as image 3 loads them
    inited = true;
    force = true;
}

void meter_ui_enter(struct meter_trend *storage, uint32_t now) {
    trend = storage;
    meterfmt_trend_reset(trend);
    trend_func = METER_FUNC_COUNT;
    trend_n = 0;
    trend_at = now;
    meter_ui_init();
}

static void paint(void) {
    ui_meter_draw(&view);
    if (ui_menu_is_open(&menu)) ui_menu_draw(&menu);
    sysmenu_msg_draw();
}

bool meter_ui_poll(uint32_t now) {
    if (!trend) return false;  // not entered yet
    if (!inited) meter_ui_init();
    trend_tick(now);
    if (sysmenu_msg_tick()) force = true;  // About's clock
    if (now - last_draw < DRAW_MS || (!force && now - last_check < CHECK_MS)) return false;
    last_check = now;
    fill(&view, now);
    if (!force && gfx_view_hash(&view, sizeof view) == shown) return false;
    ui_time_begin(UI_TIME_METER);
    frame_send(paint);
    ui_time_end(UI_TIME_METER);
    shown = gfx_view_hash(&view, sizeof view);
    force = false;
    last_draw = now;
    return true;
}

void meter_ui_redraw(void) { force = true; }  // after an overlay drawn by someone else (power_ui.c)

void meter_ui_toast(const char *text, uint32_t now) {
    copy(toast, sizeof toast, text);
    toast_until = now + TOAST_MS;
    force = true;
}

void meter_ui_log(void) {
    struct meter_reading r;
    struct meter_session s;
    struct meter_stats st;
    char hx[3 * METER_FRAME_LEN], label[16];
    meter_stats(&st);
    if (!meter_latest(&r)) {
        log_printf("meter: no frame yet (%s, line errors %lu)", link_name(meter_link()), st.line_errors);
        return;
    }
    meter_session(&s);
    frame_hex(hx, r.raw);
    meterfmt_lcd_label(r.d.range_label, label, sizeof label);
    log_printf("frame %s = %s %s %s %s%s shown %s%s%s n=%lu bad=%lu hb=%lu %s", hx, r.d.text, r.d.unit,
               meter_func_name(r.d.func), label, r.d.autorange ? " auto" : " manual", s.text, s.hold ? " HOLD" : "",
               s.rel ? " REL" : "", st.frames, st.bad, st.hb_repeats, link_name(meter_link()));
}

// Trig/REL: a tap toggles auto hold, a 1 s hold relative mode (owner, 2026-12-03; swapped from stock's REL tap). The hold
// first takes back what its tap did: auto hold and the manual hold as they were.
static bool trig_was_autohold, trig_was_hold;
static void on_key(int key, uint32_t now);

static void autohold_toggle(const struct meter_session *s, uint32_t now) {
    trig_was_autohold = s->autohold;
    trig_was_hold = s->hold;
    if (s->autohold) {
        meter_autohold(false);  // the state row's AUTO HOLD goes: no toast (owner, 2026-12-05)
    } else {
        meter_hold(false);
        meter_autohold(true);
        meter_ui_toast("Auto hold: holds steady values", now);
    }
}

void meter_ui_hold(int key, uint32_t now) {
    if (key != KEY_TRIG || ui_menu_is_open(&menu) || sysmenu_msg_shown()) return;
    meter_autohold(trig_was_autohold);
    if (trig_was_hold) meter_hold(true);
    struct meter_session s;
    meter_session(&s);
    if (s.rel) {
        meter_rel(false);  // the REL tag shows it
    } else if (!meter_rel(true)) {
        meter_ui_toast("Relative: no reading", now);
    }
    force = true;
}

// Down shows the trend, Up hides it; Left and Right make its span shorter or longer (10 s, 1 min, 10 min, 1 h), which
// restarts it, in either view.
static void trend_key(int key, uint32_t now) {
    if (key == KEY_DOWN || key == KEY_UP) {
        big = key == KEY_UP;
        return;
    }
    char msg[32] = "Trend span ";
    if ((key == KEY_RIGHT && span + 1 >= METER_SPANS) || (key == KEY_LEFT && span == 0)) {
        copy(msg + 11, sizeof msg - 11, meterfmt_span_name(span));
        copy(msg + strlen(msg), sizeof msg - strlen(msg), ", limit");
    } else {
        span = (uint8_t)(span + (key == KEY_RIGHT ? 1 : -1));
        meterfmt_trend_reset(trend);
        copy(msg + 11, sizeof msg - 11, meterfmt_span_name(span));
        if (!big) return;  // the trend's label shows it; the big view has none
    }
    meter_ui_toast(msg, now);
}

void meter_ui_tick(uint32_t now) {
    struct meter_reading r;
    bool have = meter_latest(&r);
    if (have) hv_update(now);
    hv_shown = hv_on && have && hv_state.on;
}

void meter_ui_led(bool *hold, bool *warn, uint32_t *reading_ms) {
    struct meter_session s;
    meter_session(&s);
    *hold = s.hold || s.held;
    *warn = hv_shown;
    *reading_ms = fed_ms;
}

bool meter_ui_hv_on(void) { return hv_on; }
unsigned meter_ui_hv_volts(bool ac) { return ac ? hv_ac : hv_dc; }
unsigned meter_ui_hv_colour(void) { return hv_colour; }
void meter_ui_set_hv_on(bool on) { hv_on = on; }
bool meter_ui_set_hv_volts(bool ac, unsigned v) {
    if (v < METER_HV_MIN || v > METER_HV_MAX) return false;
    *(ac ? &hv_ac : &hv_dc) = (uint8_t)v;  // the new threshold applies from the next frame
    return true;
}
bool meter_ui_set_hv_colour(unsigned c) {
    if (c >= METER_HV_COLOURS) return false;
    hv_colour = (uint8_t)c;
    return true;
}
unsigned meter_ui_dbm_ref(void) { return dbm_ref; }
bool meter_ui_set_dbm_ref(unsigned r) {
    if (r >= METER_DBM_REFS) return false;
    dbm_ref = (uint8_t)r;
    return true;
}

uint8_t meter_ui_trend_span(void) { return span; }
void meter_ui_set_trend_span(uint8_t s) {
    span = s < METER_SPANS ? s : METER_SPAN_DEFAULT;
    if (trend) meterfmt_trend_reset(trend);
}

bool meter_ui_trend_shown(void) { return !big; }
void meter_ui_show_trend(bool on) { big = !on; }
bool meter_ui_debug(void) { return debug; }
void meter_ui_set_debug(bool on) { debug = on; }

uint32_t meter_ui_state(void) { return ui_menu_state(&menu); }

static int32_t op_get(uint16_t id) {
    int32_t v;
    if (sysmenu_get(id, &v)) return v;
    struct meter_session s;
    meter_session(&s);
    switch (id) {
    case UI_METER_SPAN: return span;
    case UI_METER_TREND: return !big;
    case UI_METER_AUTOHOLD: return s.autohold;
    case UI_METER_DEBUG: return debug;
    case UI_METER_LOG: return logs_app_meter_log();
    case UI_METER_LOGINT: return (int32_t)logs_app_interval();
    case UI_METER_HV: return hv_on;
    case UI_METER_HV_DC: return hv_dc;
    case UI_METER_HV_AC: return hv_ac;
    case UI_METER_HV_COLOUR: return hv_colour;
    case UI_METER_DBM: return dbm_ref;
    case UI_METER_DIODE: return meter_diode_beep();
    default: return 0;
    }
}

static void op_set(uint16_t id, int32_t v) {
    if (sysmenu_set(id, v)) return;
    switch (id) {
    case UI_METER_SPAN: meter_ui_set_trend_span((uint8_t)v); break;
    case UI_METER_TREND: big = v == 0; break;
    case UI_METER_AUTOHOLD:
        if (v) meter_hold(false);  // as the Trig hold: auto hold replaces a manual hold
        meter_autohold(v != 0);
        break;
    case UI_METER_DEBUG: debug = v != 0; break;
    case UI_METER_LOG:
        if (!logs_app_set_meter_log(v != 0, board_millis())) meter_ui_toast("No data flash", board_millis());
        break;
    case UI_METER_LOGINT: logs_app_set_interval((unsigned)v); break;  // for the next log
    case UI_METER_HV: hv_on = v != 0; break;
    case UI_METER_HV_DC: case UI_METER_HV_AC: meter_ui_set_hv_volts(id == UI_METER_HV_AC, (unsigned)v); break;
    case UI_METER_HV_COLOUR: meter_ui_set_hv_colour((unsigned)v); break;
    case UI_METER_DBM: meter_ui_set_dbm_ref((unsigned)v); break;
    case UI_METER_DIODE: meter_set_diode_beep(v != 0); break;
    default: break;
    }
}

static void op_action(uint16_t id) { sysmenu_action(id); }

static const ui_menu_ops_t menu_ops = {op_get, op_set, op_action, NULL, NULL};

static void on_key(int key, uint32_t now) {
    enum meter_func t = meter_target();
    struct meter_session s;
    meter_session(&s);
    switch (key) {
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: {  // F3 (A) and F4 from current: the current keys
            enum meter_func f = meterfmt_f_key(key - KEY_F1, t, meter_freq_enabled());
            meter_select(f, meter_is_current(f));
            break;
        }
        case KEY_MEASURE:
            meter_range_step();
            break;
        case KEY_AUTO:
            meter_autorange();
            break;
        case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT: trend_key(key, now); break;
        case KEY_PLAY:  // stock's hold key (080350A8, key 18); in auto hold it lets go of the held reading
            if (!s.autohold) meter_hold(!s.hold);
            else if (s.held) meter_autohold_release();
            else meter_ui_toast("Auto hold: no steady reading", now);
            break;
        case KEY_TRIG: autohold_toggle(&s, now); break;  // stock's relative key (key 17): REL is its hold here
        case KEY_BACK: meter_clear_stats(); meterfmt_trend_reset(trend); break;
        default: break;
    }
}

// System opens Settings: the Meter page and the shared System page; keys go to the menu while it is open
static bool settings_key(int key, uint32_t now) {
    int r = sysmenu_msg_key(key);
    if (r == SYSMENU_KEY_RESTORED) {
        menu.depth = 0;  // its rows would show the old values for a moment
        meter_ui_toast("Defaults restored", now);
    }
    if (r != SYSMENU_KEY_FREE) return true;
    if (ui_menu_is_open(&menu)) {
        if (ui_menu_key(&menu, key) == UI_MENU_IGNORED && key == KEY_SYSTEM) menu.depth = 0;
        return true;
    }
    if (key != KEY_SYSTEM) return false;
    ui_menu_open(&menu, &ui_meter_settings, &menu_ops);
    return true;
}

// A held key repeats in the Settings menu only: the meter's own keys act once a press
void meter_ui_repeat(int key) {
    if (sysmenu_msg_shown() || !ui_menu_is_open(&menu)) return;
    if (menu.editing || key == KEY_UP || key == KEY_DOWN) ui_menu_key(&menu, key);
    force = true;
}

void meter_ui_key(int key, uint32_t now) {
    if (settings_key(key, now)) {
        force = true;
        return;
    }
    on_key(key, now);
    force = true;
}
