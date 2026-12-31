#include "meter_ui.h"

#include <stdbool.h>
#include <string.h>

#include "battery.h"
#include "battest.h"
#include "beep.h"
#include "board.h"
#include "frame.h"
#include "keys.h"
#include "modes.h"
#include "log.h"
#include "logs_app.h"
#include "meter.h"
#include "meteralarm.h"
#include "meterclamp.h"
#include "meterloop.h"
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
#define COUNT_MS 500U         // N alone redraws the screen at most this often
#define SAMPLE_MS 20U         // the reading joins the trend's open column this often (columns: meterfmt.h spans)
#define TOAST_MS 1500U

static uint32_t toast_until;
static char toast[sizeof((ui_meter_view_t *)0)->toast];
static ui_meter_view_t view;
static uint64_t shown;  // gfx_view_hash of the view last drawn
static bool inited, force = true, debug, big = true;  // big: the view without the trend (default; HOR)
static uint32_t last_draw, last_check;
static uint32_t count, count_at;  // the N in the view, and since when
static ui_menu_t menu;  // Settings (System key)
static const ui_menu_ops_t menu_ops;

static struct meter_trend *trend;  // meter_ui_lend()'s, NULL off the meter screen and until its place is free
static uint32_t trend_at, trend_n;
static enum meter_func trend_func = METER_FUNC_COUNT;
static bool trend_rel;
static int32_t trend_clamp;  // the clamp factor its values are by, 0 none
static uint8_t span = METER_SPAN_DEFAULT;  // the trend's time span (meterfmt.h), kept over power-off

static bool clamp_on;
static int32_t clamp_factor = METERCLAMP_DEFAULT;

int32_t meter_ui_clamp_in(enum meter_func f) { return clamp_on && meterclamp_takes(f) ? clamp_factor : 0; }

int32_t meter_ui_session(struct meter_session *s) {
    meter_session(s);
    int32_t clamp = meter_ui_clamp_in(s->func);
    if (clamp) meterclamp_session(s, clamp);
    return clamp;
}

static void trend_reset(void) {
    if (trend) meterfmt_trend_reset(trend);
}

// The reading shown joins the trend every SAMPLE_MS (+inf for OL, NaN without a live reading), nothing while held; a
// column of the span's slice of time keeps its lowest and highest. A new function, clamp or factor, relative or cleared
// statistics start the trend again, but not a range chosen by hand: its values are in base units (owner, 2026-12-29).
static void trend_tick(uint32_t now) {
    if (!trend || now - trend_at < SAMPLE_MS) return;
    trend_at = now;
    struct meter_session s;
    int32_t clamp = meter_ui_session(&s);
    if (s.func != trend_func || s.rel != trend_rel || (s.n < trend_n && !s.by_range) || clamp != trend_clamp) trend_reset();
    trend_clamp = clamp;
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

static const char *const base_units[] = {"V", "A", UI_OHM, "F", "Hz"};

static int digits_in(const char *t) {
    int n = 0;
    for (; *t; t++) n += *t >= '0' && *t <= '9';
    return n;
}

// A statistic in the reading's unit (not repeated) and decimals. Its place on the screen is fixed, so one from a much higher
// range gets fewer decimals, to five digits, then its own unit and three digits (two and a sign)
static void stat(char *out, size_t n, double value, const struct meter_session *s, enum meter_base base) {
    if (!s->n || !s->have || s->last.scale <= 0 || value != value) {
        copy(out, n, "----");
        return;
    }
    double v = value / s->last.scale, a = v < 0 ? -v : v;
    int decimals = s->last.decimals;
    do meterfmt_fixed(out, (int)n, v, decimals);
    while (digits_in(out) > 5 && decimals-- > 0);
    if (digits_in(out) <= 5) return;
    double step = 1;
    while (a / step >= (v < 0 ? 99.5 : 999.5)) step *= 10;
    a = (double)(int)(a / step + 0.5) * step * s->last.scale;
    ui_fmt_si_short(out, (float)(v < 0 ? -a : a), base_units[base]);
}

// The voltage warning: its settings (Settings > Meter, SYST:DMM:CONT WARNING...) and its state, moved per U15 frame
static bool hv_on = true;
static struct meterfmt_hv hv_state = {false, METER_FUNC_COUNT + 1, 0};
static uint8_t hv_dc = METER_HV_DC, hv_ac = METER_HV_AC, hv_colour;
static uint8_t dbm_ref;  // Settings > Meter > dBm: 0 off, else meterfmt_dbm_ohms' index
static uint32_t hv_seq, fed_ms;  // fed_ms: when the last frame the session took arrived (the key light's blip)
static bool hv_shown;
static struct meterloop loop_cfg = METERLOOP_DEFAULT;
static bool batt_on;  // the battery test's view: dropped in meter_ui_tick once DC V is no longer the target
static struct battest batt;
static uint32_t batt_seq;  // the last frame it took, or one from before it started
static bool loop_on;  // the loop view: dropped in meter_ui_tick once mA DC is no longer the target

// The reading on the loop: not a relative delta, OL or none
static bool loop_eval(const struct meter_session *s, struct meterloop_out *o) {
    if (!s->have || s->ol || s->rel || s->func != METER_DCMA) return false;
    meterloop_eval(&loop_cfg, (float)s->shown * 1000.0f, o);
    return true;
}
// Whether the digits show the loop's value instead of the current (Big digits Scaled; OPEN has none)
static bool loop_in_digits(const struct meterloop_out *o) {
    return (loop_cfg.flags & METERLOOP_F_SCALED) && o->state != METERLOOP_OPEN;
}

// The loop's text and, with Big digits Scaled, its value in the digits
static void loop_fill(ui_meter_view_t *v, const struct meter_session *s) {
    copy(v->func, sizeof v->func, loop_cfg.flags & METERLOOP_F_ZERO ? "0-20mA" : "4-20mA");
    struct meterloop_out o;
    if (!loop_eval(s, &o)) return;
    char ma[24];
    copy(ma, sizeof ma, s->text);
    copy(ma + strlen(ma), sizeof ma - strlen(ma), s->last.unit);
    meterloop_text(v->loop, sizeof v->loop, &loop_cfg, &o, ma);
    if (loop_in_digits(&o)) {
        meterloop_value(v->reading, sizeof v->reading, &loop_cfg, &o);
        copy(v->unit, sizeof v->unit, meterloop_unit(&loop_cfg));
    }
}

// While S is held: the live reading as the digits would show it, with its unit if that isn't theirs
static void live_fill(ui_meter_view_t *v, const struct meter_session *s) {
    struct meter_decoded d;
    if (!meter_fed(&d) || !d.valid || d.func != s->func || !s->have || meter_link() != METER_LINK_OK) return;
    struct meter_session l;
    meter_session(&l);
    l.hold = false;
    meterfmt_session_feed(&l, &d);
    int32_t clamp = meter_ui_clamp_in(l.func);
    if (clamp) meterclamp_session(&l, clamp);
    char b[24];
    copy(b, sizeof b, l.text);
    bool unit = !l.ol && strcmp(l.last.unit, s->last.unit);
    struct meterloop_out o;
    if (meter_ui_loop() && loop_eval(s, &o) && loop_in_digits(&o) && loop_eval(&l, &o)) {
        unit = !loop_in_digits(&o);  // OPEN has no value: its mA
        if (!unit) meterloop_value(b, sizeof b, &loop_cfg, &o);
    }
    if (unit) copy(b + strlen(b), sizeof b - strlen(b), l.last.unit);
    ui_meter_text(v->live, sizeof v->live, b);
}

// The limit alarm: judged every CHECK_MS on the meter screen, on what the big digits show
static struct meteralarm alarm_cfg;
static enum meteralarm_state alarm_state;
static struct meteralarm_beep alarm_beep;
static uint32_t alarm_at;
static bool alarm_elsewhere;  // the reading is of another quantity than the limits
static const uint16_t alarm_steps[] = {60, 60, 60, 60, 60};  // three short beeps: no other sound has three

// S in volts still: its digit times the clamp's factor is the meter's own step, which the hysteresis goes by
static void alarm_input(struct meteralarm_in *in, const struct meter_session *s) {
    int32_t clamp = meter_ui_clamp_in(s->func);
    float k = clamp ? (float)meterclamp_per_volt(clamp) : 1.0f;
    in->held = s->hold || s->held;
    in->live = s->have && !s->ol && meter_link() == METER_LINK_OK;
    in->qty = (uint8_t)(s->func == METER_CONT || s->func == METER_DIODE || s->func >= METER_FUNC_COUNT ? METERALARM_NONE
                        : clamp ? METERALARM_A : (enum meteralarm_qty)meterfmt_func_base(s->func));
    in->over = 0;
    if (s->have && s->ol && meter_link() == METER_LINK_OK && (in->qty == METERALARM_V || in->qty == METERALARM_A)) {
        in->over = s->last.negative ? -1 : 1;
    }
    in->value = (float)s->shown * k;
    in->digit = (float)s->last.scale * k;
    for (int i = 0; i < s->last.decimals; i++) in->digit /= 10.0f;
    struct meterloop_out o;
    if (meter_ui_loop() && loop_eval(s, &o) && loop_in_digits(&o)) {
        in->qty = METERALARM_LOOP;
        in->value = o.value;
        in->digit = loop_cfg.flags & METERLOOP_F_WHOLE ? 1.0f : 0.1f;
    }
}

// MARK and thousandths V without the zeros at its end: ">5", "<-0.25"
static size_t limit(char *out, char mark, int32_t v) {
    *out = mark;
    ui_fmt_fixed(out + 1, v, 3);
    size_t n = strlen(out);
    while (out[n - 1] == '0') n--;
    if (out[n - 1] == '.') n--;
    out[n] = 0;
    return n;
}

// What sets it off: "<" below the low limit, ">" above the high one, the unit once
static void limits_fill(ui_meter_view_t *v) {
    int32_t low = alarm_cfg.low, high = alarm_cfg.high;
    if (alarm_cfg.mode == METERALARM_OUTSIDE && low > high) low = alarm_cfg.high, high = alarm_cfg.low;
    char *p = v->limits;
    if (alarm_cfg.mode != METERALARM_ABOVE) p += limit(p, '<', low);
    if (alarm_cfg.mode == METERALARM_OUTSIDE) *p++ = ' ';
    if (alarm_cfg.mode != METERALARM_BELOW) p += limit(p, '>', high);
    bool loop = meteralarm_qty(&alarm_cfg) == METERALARM_LOOP;
    copy(p, sizeof v->limits - (size_t)(p - v->limits), loop ? meterloop_unit(&loop_cfg) : meteralarm_unit_names[alarm_cfg.unit]);
}

static void alarm_judge(uint32_t now) {
    struct meter_session s;
    struct meteralarm_in in;
    meter_session(&s);
    alarm_input(&in, &s);
    alarm_state = meteralarm_judge(&alarm_cfg, alarm_state, &in);
    if (!s.have) return;  // a switch: what the reading will be of isn't known yet
    bool other = in.qty != meteralarm_qty(&alarm_cfg);
    if (other && !alarm_elsewhere) {
        char msg[32] = "Alarm paused: set in ";
        copy(msg + strlen(msg), sizeof msg - strlen(msg), meteralarm_unit_names[alarm_cfg.unit]);
        meter_ui_toast(in.qty == METERALARM_NONE ? "Alarm paused in this function" : msg, now);
    }
    alarm_elsewhere = other;
}

static void alarm_tick(uint32_t now) {
    if (meter_ui_battery()) {  // the test has its own verdict: no limit alarm over it
        alarm_state = METERALARM_IDLE;
        return;
    }
    if (now - alarm_at < CHECK_MS) return;
    alarm_at = now;
    if (alarm_cfg.mode != METERALARM_OFF) alarm_judge(now);
    if (meteralarm_beep(&alarm_beep, alarm_state, beep_busy(), now)) {
        beep_play(alarm_steps, sizeof alarm_steps / sizeof alarm_steps[0], now);
    }
}

// Once per frame the session took: one left out (a switch, the settle, a range change's first) keeps the state
static void hv_update(uint32_t now) {
    struct meter_decoded d;
    uint32_t seq = meter_fed(&d);
    if (!seq || seq == hv_seq) return;
    hv_seq = seq;
    fed_ms = now ? now : 1;
    if (meter_link() == METER_LINK_OK) meterfmt_hv_update(&hv_state, &d, hv_dc, hv_ac);  // stale: kept
}

// Each frame the session took, but for a held reading; without the meter chip it waits
static void batt_update(uint32_t now) {
    struct meter_decoded d;
    struct meter_session s;
    uint32_t seq = meter_fed(&d);
    if (meter_link() != METER_LINK_OK) battest_reset(&batt);
    if (!seq || seq == batt_seq) return;
    batt_seq = seq;
    meter_session(&s);
    if (!s.hold && d.valid && d.func == METER_DCV) battest_feed(&batt, (float)d.value, d.ol, now);
}

// The view of the battery test: its own tag and picture, nothing of DC V's that would need explaining
static void batt_fill(ui_meter_view_t *v) {
    copy(v->func, sizeof v->func, "BATTERY");
    v->ranged = v->autohold = v->held = v->rel = false;
    v->range[0] = v->clamp[0] = 0;
    v->batt = (uint8_t)(battest_state(&batt) + 1);
    v->batt_percent = (uint8_t)battest_percent(&batt);
    v->batt_kind = battest_kind(&batt);
    if (battest_state(&batt) == BATTEST_WAIT) return;
    if (batt.mv >= 1000000) {
        copy(v->batt_volts, sizeof v->batt_volts, "OL");
        return;
    }
    meterfmt_fixed(v->batt_volts, sizeof v->batt_volts, (double)batt.mv / 1000.0, 2);
    copy(v->batt_volts + strlen(v->batt_volts), sizeof v->batt_volts - strlen(v->batt_volts), " V");
}

// N for the view: every frame from U15 raises it, so it moves twice a second and not while the big view hides it; at once
// from 0 or when it starts again
static uint32_t shown_count(uint32_t n, uint32_t now) {
    if (n < count || (n && !count) || (!big && n != count && now - count_at >= COUNT_MS)) {
        count = n;
        count_at = now;
    }
    return count;
}

static void fill(ui_meter_view_t *v, uint32_t now) {
    struct meter_reading r;
    struct meter_session s;
    struct meter_stats st;
    bool have = meter_latest(&r);
    int32_t clamp = meter_ui_session(&s);
    meter_stats(&st);
    enum meter_func t = meter_target();
    memset(v, 0, sizeof *v);

    bool tf = t < METER_FUNC_COUNT;
    copy(v->func, sizeof v->func, !tf ? "?" : tags[t]);
    if (meter_ui_clamp_in(t)) {  // the pill and the factor say clamp: amperes, but not through the current jacks
        copy(v->func, sizeof v->func, t == METER_ACV || t == METER_ACMV ? "CLAMP AC" : "CLAMP DC");
        meterclamp_text(v->clamp, sizeof v->clamp, clamp_factor);
    }
    v->big = big;
    v->current = meter_is_current(t) || (have && meterfmt_is_current(r.d.func));  // either says current: band
    v->jack = meterfmt_jack(meter_is_current(t) ? t : have ? r.d.func : METER_FUNC_COUNT);
    v->have_frame = have;
    meter_ui_tick(now);  // also every loop pass (modes.c): the key light follows while the screen may not draw
    v->hv = hv_shown;  // the live frame: also while held or relative
    v->hv_colour = ui_warn_colour_ids[hv_colour < METER_HV_COLOURS ? hv_colour : 0];  // 0: red
    if (have) {
        v->autorange = r.d.autorange;
        v->ranged = meterfmt_has_ranges(r.d.func) || r.d.func == METER_CAP;  // capacitance: always AUTO, its range shown
        if (r.d.range_label && r.d.range_label[0] != ' ') {
            ui_meter_text(v->range, sizeof v->range, r.d.range_label);
        }
        if (debug) frame_hex(v->frame_hex, r.raw);
    }
    v->alarm = (uint8_t)alarm_state;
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

    enum meter_base base = clamp ? BASE_A : meterfmt_func_base(s.func);
    v->have = s.have;
    v->ol = s.ol;
    if (s.have) {
        copy(v->reading, sizeof v->reading, s.text);
        ui_meter_text(v->unit, sizeof v->unit, s.last.unit);
        // AC V and mV as dBm (OpenOSC d733ac4), to 0.1 dB (about the meter's AC accuracy); not of a relative delta
        float dbm;
        unsigned ohms = meterfmt_dbm_ohms(dbm_ref);
        if (!clamp && !s.ol && !s.rel && meterfmt_dbm(s.func, s.shown, ohms, &dbm)) {
            char b[24];
            meterfmt_fixed(b, sizeof b, (double)dbm, 1);
            size_t n = strlen(b);
            copy(b + n, sizeof b - n, ohms == 50 ? "dBm" : "dBm 600OHM");  // 50 ohm is dBm's usual reference; no space, as every unit
            ui_meter_text(v->dbm, sizeof v->dbm, b);
        }
    }
    if (s.rel) eng(v->rel_ref, sizeof v->rel_ref, s.rel_ref, base);
    if (meter_ui_loop()) loop_fill(v, &s);
    // The limits (not while held: the alarm watches neither value then) and the live reading: no colour runs are left for
    // them beside the debug line, nor for the live one over the trend (docs/internals.md)
    bool held = s.hold || s.held;
    if (!debug && !held && alarm_state != METERALARM_IDLE) limits_fill(v);
    if (meter_ui_battery()) batt_fill(v);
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
    if (!debug && big && have && held) live_fill(v, &s);
    if (!ui_meter_shows_live(v)) memset(v->live, 0, sizeof v->live);  // not drawn: all of it out of the view's hash
    stat(v->min, sizeof v->min, s.min, &s, base);
    stat(v->max, sizeof v->max, s.max, &s, base);
    stat(v->avg, sizeof v->avg, meterfmt_session_avg(&s), &s, base);
    v->n = shown_count(s.n, now);
    v->bad = st.bad;
    v->debug = debug;
    if (debug) v->frames = st.frames;  // only then: it would redraw the screen on every frame
    if (!big) {  // else not drawn: a trend change mustn't cause a redraw
        v->trend = (ui_trend_t){NULL, NULL, METER_TREND_N, 0, 0, METER_TREND_N,
                                trend_min_span(&s), base_units[base], meterfmt_span_name(span), UI_CH2};
        if (trend) {
            v->trend.lo = trend->lo, v->trend.hi = trend->hi;
            v->trend.first = trend->first, v->trend.n = trend->n;
            v->trend_seq = trend->seq;
        }
    }

    // OpenOSC's groups (meterfmt_f_key): the unit over the group; the top bar names the function (owner, 2026-12-05)
    bool cur = meter_is_current(t), fq = meter_freq_enabled();
    v->key_title[0] = "V", v->key_title[1] = "Res/Cap", v->key_title[2] = "A", v->key_title[3] = cur ? "mA" : "mV";
    v->key_value[0] = fq ? "DC/AC/Hz" : "DC/AC";
    v->key_value[1] = UI_OHM_WIDE UI_SPEAKER UI_DIODE " F";
    v->key_value[2] = v->key_value[3] = "DC/AC";
    if (cur) v->key_value[3] = "DC/AC/4-20";  // F4 in current: mA DC, mA AC, the 4-20 mA loop
    v->key_sel = (int8_t)(meter_ui_battery() ? -1  // none: F1-F4 all leave it
                          : t == METER_DCV || t == METER_ACV || t == METER_FREQ ? 0
                          : t == METER_OHM || t == METER_CONT || t == METER_DIODE || t == METER_CAP ? 1
                          : t == METER_DCA || t == METER_ACA ? 2
                          : t == METER_DCMV || t == METER_ACMV || t == METER_DCMA || t == METER_ACMA ? 3 : -1);
}

void meter_ui_init(void) {
    modes_send_palette(GFX_PALETTE_CD);  // the toolkit's colours, as image 3 loads them
    inited = true;
    force = true;
}

void meter_ui_lend(struct meter_trend *storage) {
    trend = storage;
    trend_reset();
}

void meter_ui_enter(uint32_t now) {
    trend = NULL;
    trend_func = METER_FUNC_COUNT;
    trend_n = 0;
    trend_at = now;
    alarm_state = METERALARM_IDLE;  // judged afresh, and said again if it pauses
    alarm_elsewhere = false;
    meter_ui_init();
}

static void paint(void) {
    ui_meter_draw(&view);
    if (ui_menu_is_open(&menu)) ui_menu_draw(&menu);
    sysmenu_msg_draw();
}

bool meter_ui_poll(uint32_t now) {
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
// Free for a progress notice: no toast up, or the FPGA install's own (it changes with the percentage)
bool meter_ui_toast_free(uint32_t now) { return (int32_t)(now - toast_until) >= 0 || !strncmp(toast, "FPGA", 4); }

void meter_ui_log(void) {
    struct meter_reading r;
    struct meter_session s;
    struct meter_stats st;
    char hx[3 * METER_FRAME_LEN], label[16];
    meter_stats(&st);
    if (!meter_latest(&r)) {
        log_printf("meter: no frame yet (%s, line errors %lu)", link_name(meter_link()), (unsigned long)st.line_errors);
        return;
    }
    meter_session(&s);
    frame_hex(hx, r.raw);
    meterfmt_lcd_label(r.d.range_label, label, sizeof label);
    log_printf("frame %s = %s %s %s %s%s shown %s%s%s n=%lu bad=%lu hb=%lu %s", hx, r.d.text, r.d.unit,
               meter_func_name(r.d.func), label, r.d.autorange ? " auto" : " manual", s.text, s.hold ? " HOLD" : "",
               s.rel ? " REL" : "", (unsigned long)st.frames, (unsigned long)st.bad, (unsigned long)st.hb_repeats, link_name(meter_link()));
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
    if (key != KEY_TRIG || meter_ui_battery() || ui_menu_is_open(&menu) || sysmenu_msg_shown()) return;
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

// Up and Down: the next higher or lower range, manual from then on (owner, 2026-12-29)
static void range_key(bool up, uint32_t now) {
    char msg[32] = "Range ";
    const char *label;
    switch (meter_range_nudge(up, &label)) {
        case METER_NUDGE_SENT: ui_meter_text(msg + 6, sizeof msg - 6, label); break;
        case METER_NUDGE_END: copy(msg, sizeof msg, up ? "Highest range" : "Lowest range"); break;
        case METER_NUDGE_NONE: copy(msg, sizeof msg, "No ranges here"); break;
        default: return;  // the function is still switching
    }
    meter_ui_toast(msg, now);
}

// Left and Right make the trend's span shorter or longer (10 s, 1 min, 10 min, 1 h), which restarts it; nothing in the
// big view.
static void span_key(int key, uint32_t now) {
    if (big) return;
    char msg[32] = "Trend span ";
    if ((key == KEY_RIGHT && span + 1 >= METER_SPANS) || (key == KEY_LEFT && span == 0)) {
        copy(msg + 11, sizeof msg - 11, meterfmt_span_name(span));
        copy(msg + strlen(msg), sizeof msg - strlen(msg), ", limit");
    } else {
        span = (uint8_t)(span + (key == KEY_RIGHT ? 1 : -1));
        trend_reset();
        copy(msg + 11, sizeof msg - 11, meterfmt_span_name(span));
    }
    meter_ui_toast(msg, now);
}

void meter_ui_tick(uint32_t now) {
    if (loop_on && meter_target() != METER_DCMA) loop_on = false;  // another function, by a key, SCPI or a resume
    if (batt_on && meter_target() != METER_DCV) batt_on = false;
    struct meter_reading r;
    bool have = meter_latest(&r);
    if (have) hv_update(now);
    if (batt_on) batt_update(now);
    hv_shown = hv_on && have && hv_state.on;
    alarm_tick(now);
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
    trend_reset();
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
    case UI_METER_ALARM: return alarm_cfg.mode;
    case UI_METER_ALARM_UNIT: return alarm_cfg.unit;
    case UI_METER_ALARM_HIGH: return alarm_cfg.high;
    case UI_METER_ALARM_LOW: return alarm_cfg.low;
    case UI_METER_CLAMP: return clamp_on;
    case UI_METER_CLAMP_PRESET: return meterclamp_preset(clamp_factor);
    case UI_METER_CLAMP_FACTOR: return clamp_factor;
    case UI_METER_LOOP_PRESET: return meterloop_preset(&loop_cfg);
    case UI_METER_LOOP_LOW: return loop_cfg.low;
    case UI_METER_LOOP_HIGH: return loop_cfg.high;
    case UI_METER_LOOP_UNIT: return loop_cfg.unit;
    case UI_METER_LOOP_RES: return !!(loop_cfg.flags & METERLOOP_F_WHOLE);
    case UI_METER_LOOP_INPUT: return !!(loop_cfg.flags & METERLOOP_F_ZERO);
    case UI_METER_LOOP_XFER: return !!(loop_cfg.flags & METERLOOP_F_SQRT);
    case UI_METER_LOOP_NAMUR: return !!(loop_cfg.flags & METERLOOP_F_NAMUR);
    case UI_METER_LOOP_DIGITS: return !!(loop_cfg.flags & METERLOOP_F_SCALED);
    default: return 0;
    }
}

// A change is judged afresh: no hysteresis from the limits before
static void alarm_set(struct meteralarm c) {
    if (!meteralarm_valid(&c)) return;
    alarm_cfg = c;
    alarm_state = METERALARM_IDLE;
    alarm_elsewhere = false;
}

static void loop_flag(uint8_t bit, int32_t on) { loop_cfg.flags = (uint8_t)(on ? loop_cfg.flags | bit : loop_cfg.flags & ~bit); }

static void op_set(uint16_t id, int32_t v) {
    if (sysmenu_set(id, v)) return;
    struct meteralarm al = alarm_cfg;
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
    case UI_METER_ALARM: al.mode = (uint8_t)v, alarm_set(al); break;
    case UI_METER_ALARM_UNIT: al.unit = (uint8_t)v, alarm_set(al); break;  // the limits keep their figures
    case UI_METER_ALARM_HIGH: al.high = v, alarm_set(al); break;
    case UI_METER_ALARM_LOW: al.low = v, alarm_set(al); break;
    case UI_METER_CLAMP: clamp_on = v != 0; break;
    case UI_METER_CLAMP_PRESET: if (meterclamp_preset_factor((int)v)) clamp_factor = meterclamp_preset_factor((int)v); break;
    case UI_METER_CLAMP_FACTOR: if (meterclamp_valid(v)) clamp_factor = v; break;
    case UI_METER_LOOP_PRESET: meterloop_set_preset(&loop_cfg, (int)v); break;
    case UI_METER_LOOP_LOW: loop_cfg.low = meterloop_align(&loop_cfg, v); break;
    case UI_METER_LOOP_HIGH: loop_cfg.high = meterloop_align(&loop_cfg, v); break;
    case UI_METER_LOOP_UNIT: if (v >= 0 && v < METERLOOP_UNITS) loop_cfg.unit = (uint8_t)v; break;
    case UI_METER_LOOP_RES: meterloop_set_whole(&loop_cfg, v != 0); break;
    case UI_METER_LOOP_INPUT: loop_flag(METERLOOP_F_ZERO, v); break;
    case UI_METER_LOOP_XFER: loop_flag(METERLOOP_F_SQRT, v); break;
    case UI_METER_LOOP_NAMUR: loop_flag(METERLOOP_F_NAMUR, v); break;
    case UI_METER_LOOP_DIGITS: loop_flag(METERLOOP_F_SCALED, v); break;
    default: break;
    }
}

static void op_action(uint16_t id) {
    if (id == UI_METER_LOOP_RESET) loop_cfg = (struct meterloop)METERLOOP_DEFAULT;  // OpenOSC's Reset to 0-100%
    else if (id == UI_METER_BATTERY) {
        if (meter_target() != METER_DCV) meter_select(METER_DCV, false);
        meter_ui_set_battery(true);
        menu.depth = 0;  // the picture, not the menu over it
    } else sysmenu_action(id);
}

bool meter_ui_loop(void) { return loop_on && meter_target() == METER_DCMA; }
void meter_ui_set_loop(bool on) { loop_on = on && meter_target() == METER_DCMA; }
bool meter_ui_battery(void) { return batt_on && meter_target() == METER_DCV; }
bool meter_ui_set_battery(bool on) {
    batt_on = false;
    if (!on) return true;
    if (modes_current() != MODE_METER || meter_target() != METER_DCV) return false;
    struct meter_decoded d;
    struct meter_reading r;
    meter_hold(false);
    meter_rel(false);
    if (meter_latest(&r) && r.d.func == METER_DCV && !r.d.autorange) meter_autorange();  // a range chosen by hand may be too coarse
    battest_reset(&batt);
    batt_seq = meter_fed(&d);
    batt_on = true;
    return true;
}
const struct meterloop *meter_ui_loop_settings(void) { return &loop_cfg; }
void meter_ui_set_loop_settings(const struct meterloop *c) {
    loop_cfg = meterloop_valid(c) ? *c : (struct meterloop)METERLOOP_DEFAULT;
}
void meter_ui_set_clamp(bool on) { clamp_on = on; }
int32_t meter_ui_clamp_factor(void) { return clamp_factor; }
void meter_ui_set_clamp_factor(int32_t f) { clamp_factor = meterclamp_valid(f) ? f : METERCLAMP_DEFAULT; }
const struct meteralarm *meter_ui_alarm_settings(void) { return &alarm_cfg; }
bool meter_ui_alarm_watching(void) { return modes_current() == MODE_METER && alarm_state >= METERALARM_WATCH; }
void meter_ui_set_alarm_settings(const struct meteralarm *c) {
    alarm_set(meteralarm_valid(c) ? *c : (struct meteralarm){0});
}
int32_t meter_ui_setting(uint16_t id) { return op_get(id); }
void meter_ui_set_setting(uint16_t id, int32_t v) {
    if (id == UI_METER_LOOP_RESET) op_action(id);
    else op_set(id, v);
}

static const ui_menu_ops_t menu_ops = {op_get, op_set, op_action, NULL, NULL, NULL};

static void on_key(int key, uint32_t now) {
    enum meter_func t = meter_target();
    struct meter_session s;
    meter_session(&s);
    if (meter_ui_battery()) {  // F1 and Back to volts, F2-F4 to their groups; no other key has a meaning in it
        if (key == KEY_F1 || key == KEY_BACK) {
            batt_on = false;
            meter_clear_stats();
            trend_reset();
        }
        if (key != KEY_F2 && key != KEY_F3 && key != KEY_F4) return;
    }
    switch (key) {
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: {  // F3 (A) and F4 from current: the current keys
            enum meter_func f = meterfmt_f_key(key - KEY_F1, t, meter_freq_enabled());
            bool loop = key == KEY_F4 && t == METER_ACMA;  // F4 in mA: DC, AC, the loop (mA DC), then DC
            if (!(key == KEY_F4 && loop_on)) meter_select(f, meter_is_current(f));  // loop to mA DC: no switch
            loop_on = loop;
            break;
        }
        case KEY_MEASURE:
            meter_range_step();
            break;
        case KEY_AUTO:
            meter_autorange();
            break;
        case KEY_HOR: big = !big; break;
        case KEY_UP: case KEY_DOWN: range_key(key == KEY_UP, now); break;
        case KEY_LEFT: case KEY_RIGHT: span_key(key, now); break;
        case KEY_PLAY:  // stock's hold key (080350A8, key 18); in auto hold it lets go of the held reading
            if (!s.autohold) meter_hold(!s.hold);
            else if (s.held) meter_autohold_release();
            else meter_ui_toast("Auto hold: no steady reading", now);
            break;
        case KEY_TRIG: autohold_toggle(&s, now); break;  // stock's relative key (key 17): REL is its hold here
        case KEY_BACK: meter_clear_stats(); trend_reset(); break;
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
