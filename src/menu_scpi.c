// Menu rows over SCPI, each through its menu row (scope_ui_setting) so a command and the menu can't disagree:
// OpenOSC's generic form (<menu>:CONT, <menu>:CONT:OPT?, ANAL:ACT; its GitHub #333, tokens from its
// application/remote/menus.cpp at f7d649d, code ours) for the rows it names, and our own commands (Rigol's names)
// for the rows it has none for. docs/scpi.md "Menu rows".
#include "menu_scpi.h"

#include <stddef.h>
#include <string.h>

#include "board.h"
#include "hot.h"
#include "logs_app.h"
#include "meter.h"
#include "meter_ui.h"
#include "meteralarm.h"
#include "meterclamp.h"
#include "meterloop.h"
#include "modes.h"
#include "oscfmt.h"
#include "power_scpi.h"
#include "scope.h"
#include "scope_ui.h"
#include "scpi.h"
#include "trigout.h"
#include "ui/menu_scope.h"

#define ERR_RANGE -222
#define ERR_STATE -221
#define ERR_HARDWARE -241

// ---- our own commands (OpenOSC has no row for these) ----

// words: the row's choices in value order (replies give the upper-case short form); NULL: ON|OFF|1|0
struct row {
    uint16_t id;
    const char *const *words;
    int32_t lo, hi;
};

static const char *const acq_types[] = {"NORMal", "PEAK", "HRESolution", "AVERage", NULL};  // two last: ours only
static const char *const trefs[] = {"LEFT", "CENTer", "RIGHt", NULL};  // Keysight's names
static const char *const sources[] = {"CHANnel1", "CHANnel2", "BOTH", NULL};
// MEAS:SHOW's names, in id order from UI_MEAS_COUNTER (Rigol's item names)
static const char *const items[] = {"COUNter", "FREQuency", "PERiod", "VPP", "VMAX", "VMIN",
                                    "VAVG",    "VRMS",      "RTIMe",  "FTIMe", "PDUTy", "VAMP", NULL};
_Static_assert(sizeof items / sizeof items[0] == UI_MEAS_AMP - UI_MEAS_COUNTER + 2, "one name per Measure item");

static const struct row acq_type = {UI_ACQ_MODE, acq_types, 0, 3};
static const struct row tb_tref = {UI_TB_TREF, trefs, 0, 2};
static const struct row tb_fine = {UI_TB_FINE, NULL, 0, 1};  // Keysight's :TIMebase:VERNier
static const struct row meas_source = {UI_MEAS_SOURCE, sources, 0, 2};
static const struct row meas_display = {UI_DISP_READOUTS, NULL, 0, 1};
static const struct row beeper = {UI_SYS_BEEP, NULL, 0, 1};
static const struct row single_save = {UI_TRIG_SAVE, NULL, 0, 1};

static void out_short(scpi_out_t *out, const char *word) {
    char s[16];
    size_t n = 0;
    while (word[n] && n + 1 < sizeof s && !(word[n] >= 'a' && word[n] <= 'z')) {
        s[n] = word[n];
        n++;
    }
    const char *d = word + strlen(word);  // a numeric suffix stays: CHANnel2 -> CHAN2
    while (d > word + n && d[-1] >= '0' && d[-1] <= '9') d--;  // not digits copied already
    while (*d && n + 1 < sizeof s) s[n++] = *d++;
    s[n] = '\0';
    scpi_out_str(out, s);
}

static int s_row(const scpi_req_t *req) {
    const struct row *r = req->ctx;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    long v;
    if (r->words) {
        v = scpi_param_choice(req->params, r->words);
        if (v < 0) return SCPI_ERR_ILLEGAL_VALUE;
    } else {
        bool on;
        if (!scpi_param_bool(req->params, &on)) return SCPI_ERR_ILLEGAL_VALUE;
        v = on;
    }
    scope_ui_set_setting(r->id, (int32_t)v);
    bool gated = r == &acq_type || r == &tb_fine;  // under stock's gateware some values aren't taken
    return gated && scope_ui_setting(r->id) != v ? ERR_HARDWARE : SCPI_OK;
}

// CHAN<n>:VERNier, Keysight's: Channel > Fine; -241 under stock's gateware
SLOW static int s_vern(const scpi_req_t *req) {
    bool on;
    int ch = req->nsuffix ? req->suffix[0] : 1;
    if (ch != 1 && ch != 2) return SCPI_ERR_ILLEGAL_VALUE;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_bool(req->params, &on)) return SCPI_ERR_ILLEGAL_VALUE;
    uint16_t id = ch == 2 ? UI_CH2_FINE : UI_CH1_FINE;
    scope_ui_set_setting(id, on);
    return scope_ui_setting(id) == on ? SCPI_OK : ERR_HARDWARE;
}

SLOW static int q_vern(const scpi_req_t *req, scpi_out_t *out) {
    int ch = req->nsuffix ? req->suffix[0] : 1;
    if (ch != 1 && ch != 2) return SCPI_ERR_ILLEGAL_VALUE;
    scpi_out_int(out, scope_ui_setting(ch == 2 ? UI_CH2_FINE : UI_CH1_FINE));
    return SCPI_OK;
}

// ACQ:COUNt, Keysight's: a number the gateware averages, else -222, so a host gets what it asked for or an error
SLOW static int s_count(const scpi_req_t *req) {
    long n;
    if (!scope_can_average()) return ERR_HARDWARE;
    if (!scpi_param_long(req->params, &n)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    for (int32_t i = 0; ui_avg_names[i]; i++) {
        if (n == 2L << i) return scope_ui_set_setting(UI_ACQ_AVG, i), SCPI_OK;
    }
    return ERR_RANGE;
}

// ---- trigger out: our own names, as neither OpenOSC nor Keysight has a choice of connector ----

static const char *const out_tos[] = {"OFF", "COMP", "GEN", NULL};
static const char *const out_signals[] = {"TRIGgers", "WAVEgen", NULL};  // Keysight's words
static const char *const out_pols[] = {"POSitive", "NEGative", NULL};
static const char *const out_replies[3][3] = {{"OFF", "COMP", "GEN"}, {"TRIG", "WAVE", NULL}, {"POS", "NEG", NULL}};
enum { OUT_TO, OUT_SIGNAL, OUT_POL };

SLOW static int out_err(enum trigout_err e) {
    return e == TRIGOUT_OK ? SCPI_OK : e == TRIGOUT_NONE ? ERR_HARDWARE : ERR_STATE;
}

SLOW static int s_out(const scpi_req_t *req) {
    intptr_t what = (intptr_t)req->ctx;
    int v = scpi_param_choice(req->params, what == OUT_TO ? out_tos : what == OUT_SIGNAL ? out_signals : out_pols);
    if (v < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (what == OUT_TO) return v || scope_can_trgout() ? out_err(trigout_set((enum trigout_to)v)) : SCPI_OK;
    return what == OUT_SIGNAL ? trigout_set_wave(v == 1) ? SCPI_OK : ERR_HARDWARE : out_err(trigout_set_inverted(v == 1));
}

SLOW static int q_out(const scpi_req_t *req, scpi_out_t *out) {
    intptr_t what = (intptr_t)req->ctx;
    int v = what == OUT_TO ? (int)trigout() : what == OUT_SIGNAL ? trigout_wave() : trigout_inverted();
    if (what != OUT_TO && !scope_can_trgout()) return ERR_HARDWARE;
    scpi_out_str(out, out_replies[what][v]);
    return SCPI_OK;
}

SLOW static int s_out_width(const scpi_req_t *req) {
    double s;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!oscfmt_parse(req->params, "s", &s)) return SCPI_ERR_DATA_TYPE;
    if (!scope_can_trgout()) return ERR_HARDWARE;
    if (!(s >= 0 && s <= 1)) return ERR_RANGE;
    return trigout_set_width((uint32_t)(s * 1e9 + 0.5)) ? SCPI_OK : ERR_RANGE;
}

SLOW static int q_out_width(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!scope_can_trgout()) return ERR_HARDWARE;
    scpi_out_sci(out, trigout_width() * 1e-9, 6);
    return SCPI_OK;
}

SLOW static int s_out_level(const scpi_req_t *req) {
    double v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!oscfmt_parse(req->params, "V", &v)) return SCPI_ERR_DATA_TYPE;
    if (!scope_can_trgout()) return ERR_HARDWARE;
    if (!(v >= 0 && v <= 10)) return ERR_RANGE;
    for (unsigned i = 0; i < TRIGOUT_LEVELS; i++) {
        if ((int)(v * 1e3 + 0.5) == trigout_level_mv(i)) return out_err(trigout_set_level(i));
    }
    return ERR_RANGE;
}

SLOW static int q_out_level(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!scope_can_trgout()) return ERR_HARDWARE;
    scpi_out_sci(out, trigout_level_mv(trigout_level()) * 1e-3, 3);
    return SCPI_OK;
}

// ---- segments, Keysight's commands (docs/scpi.md): OpenOSC has none ----

static const char *const acq_modes[] = {"RTIMe", "SEGMented", NULL};

SLOW static int s_mode(const scpi_req_t *req) {
    int m = scpi_param_choice(req->params, acq_modes);
    if (m < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return scope_set_segments(m == 1) ? SCPI_OK : ERR_HARDWARE;
}

SLOW static int q_mode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, scope_segments_on() ? "SEGM" : "RTIM");
    return SCPI_OK;
}

SLOW static int s_seg_count(const scpi_req_t *req) {
    long n;
    if (!scope_can_segments()) return ERR_HARDWARE;
    if (!scpi_param_long(req->params, &n)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    for (unsigned i = 0; i < SCOPE_SEGS; i++) {
        if (n == (long)scope_segments_value(i)) return scope_set_segments_n(i), SCPI_OK;
    }
    return ERR_RANGE;
}

// What: 0 the number set, 1 held, 2 the one shown (running: the newest)
SLOW static int q_seg(const scpi_req_t *req, scpi_out_t *out) {
    intptr_t what = (intptr_t)req->ctx;
    struct scope_segs s;
    if (!scope_can_segments()) return ERR_HARDWARE;
    scope_segs(&s);
    scpi_out_int(out, what == 0 ? (long)scope_segments_value(scope_segments()) : what == 1 ? s.held
                      : s.shown ? s.shown : s.held);
    return SCPI_OK;
}

SLOW static int seg_to(unsigned i, bool all) {
    struct scope_segs s;
    if (!scope_can_segments()) return ERR_HARDWARE;
    scope_segs(&s);
    if (!s.shown) return ERR_STATE;  // running, or none held
    i = i ? i : s.shown;
    if (i > s.held) return ERR_RANGE;
    return scope_segment_show(i, all) ? SCPI_OK : ERR_STATE;
}

SLOW static int s_seg_index(const scpi_req_t *req) {
    long n;
    if (!scpi_param_long(req->params, &n)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    return n < 1 || n > 255 ? ERR_RANGE : seg_to((unsigned)n, false);
}

SLOW static int s_seg_all(const scpi_req_t *req) {
    if (req->params[0]) return SCPI_ERR_DATA_TYPE;
    return seg_to(0, true);
}

// Seconds after the oldest held one's trigger, to 1 ps
SLOW static int q_seg_time(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_segs s;
    int64_t t64;
    if (!scope_can_segments()) return ERR_HARDWARE;
    scope_segs(&s);
    if (!s.shown || !scope_segment_time(s.shown, &t64)) return ERR_STATE;
    uint64_t ps = (uint64_t)(t64 % 64000000000) * 125U / 8U;
    char o[16] = ".";
    for (int i = 12; i > 0; i--, ps /= 10U) o[i] = (char)('0' + ps % 10U);
    scpi_out_int(out, (long)(t64 / 64000000000));
    scpi_out_str(out, o);
    return SCPI_OK;
}

SLOW static int q_count(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!scope_can_average()) return ERR_HARDWARE;
    scpi_out_int(out, 2L << scope_ui_setting(UI_ACQ_AVG));
    return SCPI_OK;
}

static int q_row(const scpi_req_t *req, scpi_out_t *out) {
    const struct row *r = req->ctx;
    int32_t v = scope_ui_setting(r->id);
    if (r->words) out_short(out, r->words[v]);
    else scpi_out_int(out, v);
    return SCPI_OK;
}

// MEAS:SHOW <item>[,<item>...] | NONE: exactly these items in the panel
static int s_show(const scpi_req_t *req) {
    const char *p = req->params;
    char tok[16];
    uint16_t want = 0;
    if (!p[0]) return SCPI_ERR_MISSING_PARAM;
    while (scpi_param_next(&p, tok, sizeof tok)) {
        static const char *const none[] = {"NONE", NULL};
        int i = scpi_param_choice(tok, items);
        if (i >= 0) want |= (uint16_t)(1U << i);
        else if (scpi_param_choice(tok, none) < 0) return SCPI_ERR_ILLEGAL_VALUE;
    }
    for (int i = 0; items[i]; i++) scope_ui_set_setting((uint16_t)(UI_MEAS_COUNTER + i), (want >> i) & 1U);
    return SCPI_OK;
}

static int q_show(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    bool any = false;
    for (int i = 0; items[i]; i++) {
        if (!scope_ui_setting((uint16_t)(UI_MEAS_COUNTER + i))) continue;
        if (any) scpi_out_str(out, ",");
        out_short(out, items[i]);
        any = true;
    }
    if (!any) scpi_out_str(out, "NONE");
    return SCPI_OK;
}

// ---- OpenOSC's <menu>:CONT? <row>, <menu>:CONT:OPT? <row>[,start], <menu>:CONT <row>[,<value>] ----
// A choice or toggle replies index,"name", an action ACTION; a write takes an index (or ON|OFF), an action none.
// Unknown row -224, a value off the list -222, a row the menu greys or a write while Auto Setup or Self
// calibration runs -221, the menu of another screen -113 (as OpenOSC's other profile).

enum { M_DISP, M_CHAN, M_ACQ, M_MEAS, M_DMM };
enum { ROW_VIEW_SHIFT = 0xEF };  // DISP's POSITION<n>: no menu row (UI ids end below it), a fixed number
enum { ROW_METER_REL = 0xF0, ROW_METER_RESET, ROW_METER_LOG, ROW_METER_LOGINT, ROW_METER_WARN, ROW_METER_WARNDC,
       ROW_METER_WARNAC, ROW_METER_WARNCOLOR, ROW_METER_DBM, ROW_METER_DIODE };  // the meter's rows, not the scope's menu
#define CHAN_STEP (UI_CH2_ON - UI_CH1_ON)        // CHAN2's id is CHAN1's plus this

// LOGINTERVAL's reply names, as released (the menu writes them without the space: ui_log_intervals)
static const char *const log_intervals[] = {"1 s", "2 s", "5 s", "10 s", "30 s", "1 min", "2 min", "5 min", "10 min", NULL};
static const char *const off_on[] = {"Off", "On", NULL};
static const char *const persists[] = {"Off", "Infinite", NULL};  // OpenOSC's 1-5 are times, its Infinite 6
static const char *const interps[] = {"Linear", "Sinc", NULL};  // OpenOSC's 2 is Spline: none here
static const char *const dbm_refs[] = {"Off", "50", "600", NULL};  // ui_dbm_refs' order, ohms without the UI glyph

struct cont {
    const char *token;
    uint16_t id;                // CHAN<n>: CH1's id
    const char *const *names;   // the choices; NULL: an action, or a number when max > 0
    int32_t min, max;           // a number's limits
};

// OpenOSC's LOOP rows' choices (its meter_current_loop_properties); the preset and unit names are meterloop.c's
static const char *const loop_res[] = {"0.1", "1", NULL};
static const char *const loop_inputs[] = {"4-20 mA", "0-20 mA", NULL};
static const char *const loop_xfers[] = {"Linear", "Square root", NULL};
static const char *const loop_digits[] = {"mA", "Scaled", NULL};

#define VIEW_SHIFT_NONE 500
static const struct cont disp_rows[] = {
    {"GRID", UI_DISP_GRID, off_on, 0, 0},
    {"TIMECURSORS", UI_DISP_CURSORS, off_on, 0, 0},  // one Cursors row here shows both pairs of lines
    {"VOLTAGECURSORS", UI_DISP_CURSORS, off_on, 0, 0},
    {"PERSISTENCE", UI_DISP_PERSIST, persists, 0, 0},  // these four greyed (-221) under stock's gateware
    {"INTERPOLATION", UI_DISP_INTERP, interps, 0, 0},  // and without FEATURES bit 9
    {"THINTRACE", UI_DISP_THIN, off_on, 0, 0},  // ours (OpenOSC has none), and without bit 11
    {"CLEAR", UI_DISP_CLEAR, NULL, 0, 0},
    // OpenOSC's shift of a channel's drawn trace beside CHAN:OFFS, 1/1000 of the screen's height: we have none
    {"POSITION1", ROW_VIEW_SHIFT, NULL, VIEW_SHIFT_NONE, VIEW_SHIFT_NONE},
    {"POSITION2", ROW_VIEW_SHIFT, NULL, VIEW_SHIFT_NONE, VIEW_SHIFT_NONE},
    {NULL, 0, NULL, 0, 0},
};
static const struct cont chan_rows[] = {
    {"ENABLED", UI_CH1_ON, off_on, 0, 0},  // CH1 is always on: its write is refused (-221)
    {"COUPLING", UI_CH1_COUPLING, ui_input_names, 0, 0},
    {"PROBE", UI_CH1_PROBE, ui_probe_names, 0, 0},
    {"SCALE", UI_CH1_VDIV, ui_vdiv_names, 0, 0},
    {NULL, 0, NULL, 0, 0},
};
static const struct cont acq_rows[] = {  // OpenOSC's rows (TIMEBASE, MEMORY, ...) are TIM:SCAL and ACQ:* here
    {NULL, 0, NULL, 0, 0},
};
static const struct cont meas_rows[] = {
    {"BASIS", UI_MEAS_SPAN, ui_span_names, 0, 0},
    {NULL, 0, NULL, 0, 0},
};
static const struct cont dmm_rows[] = {
    {"RELATIVE", ROW_METER_REL, off_on, 0, 0},
    {"RESETSTATISTICS", ROW_METER_RESET, NULL, 0, 0},
    {"LOGSTART", ROW_METER_LOG, NULL, 0, 0},  // starts the meter log, or stops the one running (OpenOSC's action)
    {"LOGINTERVAL", ROW_METER_LOGINT, log_intervals, 0, 0},
    {"WARNING", ROW_METER_WARN, off_on, 0, 0},  // the voltage warning (OpenOSC #327)
    {"WARNDC", ROW_METER_WARNDC, NULL, METER_HV_MIN, METER_HV_MAX},
    {"WARNAC", ROW_METER_WARNAC, NULL, METER_HV_MIN, METER_HV_MAX},
    {"WARNCOLOR", ROW_METER_WARNCOLOR, ui_warn_colours, 0, 0},
    {"DBM", ROW_METER_DBM, dbm_refs, 0, 0},  // ours: OpenOSC's readout has no setting
    {"DIODEBEEP", ROW_METER_DIODE, off_on, 0, 0},  // ours: OpenOSC's diode tones (5fb025e) have no row
    {"LOOPPRESET", UI_METER_LOOP_PRESET, meterloop_scpi_presets, 0, 0},  // the 4-20 mA loop (OpenOSC b8a6df53)
    {"LOOPLOW", UI_METER_LOOP_LOW, NULL, METERLOOP_MIN, METERLOOP_MAX},  // tenths
    {"LOOPHIGH", UI_METER_LOOP_HIGH, NULL, METERLOOP_MIN, METERLOOP_MAX},
    {"LOOPUNIT", UI_METER_LOOP_UNIT, meterloop_scpi_units, 0, 0},
    {"LOOPRES", UI_METER_LOOP_RES, loop_res, 0, 0},
    {"LOOPINPUT", UI_METER_LOOP_INPUT, loop_inputs, 0, 0},
    {"LOOPXFER", UI_METER_LOOP_XFER, loop_xfers, 0, 0},
    {"LOOPNAMUR", UI_METER_LOOP_NAMUR, off_on, 0, 0},
    {"LOOPDIGITS", UI_METER_LOOP_DIGITS, loop_digits, 0, 0},
    {"LOOPRESET", UI_METER_LOOP_RESET, NULL, 0, 0},
    {"CLAMP", UI_METER_CLAMP, off_on, 0, 0},  // a current clamp, ours: OpenOSC has none
    {"CLAMPPRESET", UI_METER_CLAMP_PRESET, meterclamp_preset_names, 0, 0},
    {"CLAMPFACTOR", UI_METER_CLAMP_FACTOR, NULL, METERCLAMP_MIN, METERCLAMP_MAX},  // hundredths of a mV/A
    {"ALARM", UI_METER_ALARM, meteralarm_mode_names, 0, 0},  // the limit alarm, ours as well
    {"ALARMUNIT", UI_METER_ALARM_UNIT, meteralarm_scpi_units, 0, 0},
    {"ALARMHIGH", UI_METER_ALARM_HIGH, NULL, -METERALARM_MAX, METERALARM_MAX},  // thousandths of the unit
    {"ALARMLOW", UI_METER_ALARM_LOW, NULL, -METERALARM_MAX, METERALARM_MAX},
    {NULL, 0, NULL, 0, 0},
};
static const struct cont *const menus[] = {disp_rows, chan_rows, acq_rows, meas_rows, dmm_rows};

static int count_names(const char *const *names) {
    int n = 0;
    while (names[n]) n++;
    return n;
}

static bool same_word(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a;
        char y = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

// The row named by the first parameter (quoted or bare, any case); *rest the text after its comma (blanks skipped,
// "" for "NAME,"), or NULL without a comma
static int find_row(const scpi_req_t *req, const struct cont **row, uint16_t *id, const char **rest) {
    int m = (int)(intptr_t)req->ctx;
    enum app_mode want = m == M_DMM ? MODE_METER : MODE_SCOPE;
    if (modes_current() != want) return SCPI_ERR_UNDEFINED_HEADER;
    const char *p = req->params;
    char tok[24];
    if (!p[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_next(&p, tok, sizeof tok)) return SCPI_ERR_ILLEGAL_VALUE;
    *rest = p > req->params && p[-1] == ',' ? p : NULL;
    while (*rest && (**rest == ' ' || **rest == '\t')) (*rest)++;
    for (const struct cont *c = menus[m]; c->token; c++) {
        if (same_word(c->token, tok)) {
            int ch = m == M_CHAN && req->nsuffix ? req->suffix[0] : 1;
            if (ch != 1 && ch != 2) return SCPI_ERR_ILLEGAL_VALUE;
            *row = c;
            *id = (uint16_t)(c->id + (ch - 1) * CHAN_STEP);
            return SCPI_OK;
        }
    }
    return SCPI_ERR_ILLEGAL_VALUE;
}

// A query that fails replies NAN and queues the error, as OpenOSC (zoyi_gui hides such a row)
static int reply_nan(scpi_out_t *out, int e) {
    scpi_out_str(out, "NAN");
    scpi_error_push(e);
    return SCPI_OK;
}

// Rows meter_ui.c sets by their menu ids: the loop, the clamp and the limit alarm
static bool meter_ui_row(uint16_t id) {
    return (id >= UI_METER_LOOP_PRESET && id <= UI_METER_CLAMP_FACTOR) || (id >= UI_METER_ALARM && id <= UI_METER_ALARM_LOW);
}

static int32_t row_value(uint16_t id) {
    if (id == ROW_VIEW_SHIFT) return VIEW_SHIFT_NONE;
    if (id == ROW_METER_REL) {
        struct meter_session s;
        meter_session(&s);
        return s.rel;
    }
    if (id == ROW_METER_LOGINT) return (int32_t)logs_app_interval();
    if (id == ROW_METER_WARN) return meter_ui_hv_on();
    if (id == ROW_METER_WARNDC || id == ROW_METER_WARNAC) return (int32_t)meter_ui_hv_volts(id == ROW_METER_WARNAC);
    if (id == ROW_METER_WARNCOLOR) return (int32_t)meter_ui_hv_colour();
    if (id == ROW_METER_DBM) return (int32_t)meter_ui_dbm_ref();
    if (id == ROW_METER_DIODE) return meter_diode_beep();
    if (meter_ui_row(id)) return meter_ui_setting(id);
    return scope_ui_setting(id);
}

static int q_cont(const scpi_req_t *req, scpi_out_t *out) {
    const struct cont *c;
    uint16_t id;
    const char *rest;
    int e = find_row(req, &c, &id, &rest);
    if (e) return reply_nan(out, e);
    if (rest) return reply_nan(out, SCPI_ERR_PARAM_NOT_ALLOWED);
    if (!c->names && c->max) {
        scpi_out_int(out, row_value(id));  // a number: its value
        return SCPI_OK;
    }
    if (!c->names) {
        scpi_out_str(out, "ACTION");
        return SCPI_OK;
    }
    int32_t v = row_value(id);
    scpi_out_int(out, v);
    scpi_out_str(out, ",\"");
    scpi_out_str(out, v >= 0 && v < count_names(c->names) ? c->names[v] : "?");
    scpi_out_str(out, "\"");
    return SCPI_OK;
}

static int q_cont_opt(const scpi_req_t *req, scpi_out_t *out) {
    const struct cont *c;
    uint16_t id;
    const char *rest;
    int e = find_row(req, &c, &id, &rest);
    if (e) return reply_nan(out, e);
    if (!c->names) return reply_nan(out, ERR_STATE);  // only a choice has options
    long start = 0;
    if (rest && (!scpi_param_long(rest, &start) || start < 0)) return reply_nan(out, ERR_RANGE);
    int total = count_names(c->names);
    if (start > total) return reply_nan(out, ERR_RANGE);
    scpi_out_int(out, total);
    scpi_out_str(out, ",");
    scpi_out_int(out, total - start);  // every list here fits one reply
    for (int i = (int)start; i < total; i++) {
        scpi_out_str(out, ",\"");
        scpi_out_str(out, c->names[i]);
        scpi_out_str(out, "\"");
    }
    return SCPI_OK;
}

static int s_cont(const scpi_req_t *req) {
    const struct cont *c;
    uint16_t id;
    const char *rest;
    int e = find_row(req, &c, &id, &rest);
    if (e) return e;
    bool ui_row = meter_ui_row(id), meter_row = ui_row || id >= ROW_METER_REL;
    if (!meter_row && scope_ui_busy()) return ERR_STATE;
    if (!c->names && !c->max) {
        if (rest) return SCPI_ERR_PARAM_NOT_ALLOWED;
        if (!meter_row) {
            if (!scope_ui_setting_enabled(id)) return ERR_STATE;
            scope_ui_run_row(id);
            return SCPI_OK;
        }
        if (id == ROW_METER_RESET) meter_clear_stats();
        else if (ui_row) meter_ui_set_setting(id, 0);  // LOOPRESET
        else if (!logs_app_set_meter_log(!logs_app_meter_log(), board_millis())) return ERR_STATE;  // no data flash
        return SCPI_OK;
    }
    if (!rest || !rest[0]) return SCPI_ERR_MISSING_PARAM;
    long v;
    double d;
    bool on;
    if (scpi_param_long(rest, &v)) {
    } else if (scpi_param_number(rest, &d, NULL)) {
        return ERR_RANGE;  // a fraction is no index
    } else if (scpi_param_bool(rest, &on)) {
        v = on;
    } else {
        return SCPI_ERR_DATA_TYPE;
    }
    if (!c->names) {  // a number: whole, within its limits
        if (v < c->min || v > c->max) return ERR_RANGE;
        if (id == ROW_VIEW_SHIFT) return SCPI_OK;  // its one value
        if (ui_row) meter_ui_set_setting(id, (int32_t)v);  // a loop's end with whole units is rounded to them
        else meter_ui_set_hv_volts(id == ROW_METER_WARNAC, (unsigned)v);
        return SCPI_OK;
    }
    if (v < 0 || v >= count_names(c->names)) return ERR_RANGE;
    if (v == row_value(id)) return SCPI_OK;  // as the keys: the choice in force commits nothing
    if (ui_row) {
        meter_ui_set_setting(id, (int32_t)v);
        return SCPI_OK;
    }
    if (id == ROW_METER_REL) return meter_rel(v != 0) ? SCPI_OK : ERR_STATE;  // nothing to be relative to
    if (id == ROW_METER_LOGINT) {
        logs_app_set_interval((unsigned)v);  // the next log's
        return SCPI_OK;
    }
    if (id == ROW_METER_WARN) {
        meter_ui_set_hv_on(v != 0);
        return SCPI_OK;
    }
    if (id == ROW_METER_WARNCOLOR) return meter_ui_set_hv_colour((unsigned)v) ? SCPI_OK : ERR_RANGE;
    if (id == ROW_METER_DBM) return meter_ui_set_dbm_ref((unsigned)v) ? SCPI_OK : ERR_RANGE;
    if (id == ROW_METER_DIODE) {
        meter_set_diode_beep(v != 0);
        return SCPI_OK;
    }
    if (!scope_ui_setting_enabled(id)) return ERR_STATE;
    scope_ui_set_setting(id, (int32_t)v);
    return row_value(id) == v ? SCPI_OK : ERR_RANGE;  // not taken: a V/div outside the probe's ten, as the keys
}

// ANAL:ACT CENTERCHANNELS|RESETPAN|TRIGGERMIDPOINT|ARMSINGLE (SAVECSV, SAVERAW: no files here, -241)
static int s_act(const scpi_req_t *req) {
    static const char *const acts[] = {"CENTERCHANNELS", "RESETPAN", "TRIGGERMIDPOINT", "ARMSINGLE", "SAVECSV", "SAVERAW", NULL};
    if (modes_current() != MODE_SCOPE) return SCPI_ERR_UNDEFINED_HEADER;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    int a = scpi_param_choice(req->params, acts);
    if (a < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (a >= 4) return ERR_HARDWARE;
    if (scope_ui_busy()) return ERR_STATE;
    return scope_ui_analyze((enum scope_ui_action)a) ? SCPI_OK : ERR_STATE;
}


#ifdef BOARD_HDS242S_V12
#include "fft_app.h"
// ---- the FFT view (fft_app.c); OpenOSC has no FFT rows, so our own commands, Rigol's names ----
static const char *const fft_sources[] = {"CHANnel1", "CHANnel2", NULL};
static const char *const fft_windows_w[] = {"HANNing", "BLACkman", "RECTangular", NULL};
static const char *const fft_units_w[] = {"DB", "LINear", NULL};
static const char *const fft_markers_w[] = {"PEAK", "CURSor", NULL};
static const struct row fft_show = {UI_FFT_SHOW, NULL, 0, 1};
static const struct row fft_source = {UI_FFT_SOURCE, fft_sources, 0, 1};
static const struct row fft_window = {UI_FFT_WINDOW, fft_windows_w, 0, 2};
static const struct row fft_unit = {UI_FFT_UNIT, fft_units_w, 0, 1};
static const struct row fft_marker = {UI_FFT_MARKER, fft_markers_w, 0, 1};

// :FFT:POINts 1024|2048|4096
static int s_fft_points(const scpi_req_t *req) {
    long v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v != 1024 && v != 2048 && v != 4096) return ERR_RANGE;
    scope_ui_set_setting(UI_FFT_POINTS, v == 1024 ? 0 : v == 2048 ? 1 : 2);
    return SCPI_OK;
}
static int q_fft_points(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, 1024L << scope_ui_setting(UI_FFT_POINTS));
    return SCPI_OK;
}

// :FFT:REFerence AUTO|<dBV> and :FFT:RANGe AUTO|<volts>: the top of the plot, the listed values only
static int fft_top_set(const scpi_req_t *req, bool db) {
    static const char *const autow[] = {"AUTO", NULL};
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    uint16_t id = db ? UI_FFT_REF : UI_FFT_RANGE;
    if (scpi_param_choice(req->params, autow) == 0) {
        scope_ui_set_setting(id, 0);
        return SCPI_OK;
    }
    double v;
    if (!scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    static const double volts[] = {10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01, 0.005, 0.002, 0.001};
    for (int i = 0; i < (db ? 9 : 13); i++) {
        double want = db ? 40.0 - 10.0 * i : volts[i];
        if (v > want - (db ? 0.5 : want * 0.01) && v < want + (db ? 0.5 : want * 0.01)) {
            scope_ui_set_setting(id, i + 1);
            return SCPI_OK;
        }
    }
    return ERR_RANGE;
}
static int s_fft_ref(const scpi_req_t *req) { return fft_top_set(req, true); }
static int s_fft_range(const scpi_req_t *req) { return fft_top_set(req, false); }
static int q_fft_top(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct fft_info i;
    fft_app_info(&i);
    if (i.top_auto) scpi_out_str(out, "AUTO");
    else scpi_out_sci(out, (double)i.top, 4);
    return SCPI_OK;
}

// :FFT:PEAK? frequency (Hz), level (dBV rms), level (V rms) of the strongest line; NAN while there is no spectrum
// :FFT:MARKer:DATA? the same at the marker; :FFT:INFO? state (OK, SLOW, OFF, FAIL, NONE), points, sample rate (Hz)
static int q_fft_peak(const scpi_req_t *req, scpi_out_t *out) {
    struct fft_info i;
    fft_app_info(&i);
    bool marker = req->ctx != NULL;
    bool ok = i.state == FFT_OK && (marker || i.peak_ok);
    float hz = marker ? i.cur_hz : i.peak_hz, db = marker ? i.cur_db : i.peak_db, v = marker ? i.cur_v : i.peak_v;
    scpi_out_sci(out, ok ? (double)hz : __builtin_nan(""), 6);
    scpi_out_str(out, ",");
    scpi_out_sci(out, ok ? (double)db : __builtin_nan(""), 5);
    scpi_out_str(out, ",");
    scpi_out_sci(out, ok ? (double)v : __builtin_nan(""), 5);
    return SCPI_OK;
}
static int q_fft_info(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct fft_info i;
    fft_app_info(&i);
    static const char *const names[] = {"NONE", "OK", "SLOW", "OFF", "FAIL", "BUSY"};
    scpi_out_str(out, names[i.state < 6 ? i.state : 0]);
    scpi_out_str(out, ",");
    scpi_out_int(out, i.n);
    scpi_out_str(out, ",");
    scpi_out_sci(out, (double)i.rate_hz, 6);
    return SCPI_OK;
}
#endif

#ifdef BOARD_HDS242S_V12
// ---- the X-Y view and the component tester (xy_app.c), our own: OpenOSC has none ----
static const char *const xy_modes_w[] = {"OFF", "XY", "COMPonent", NULL};
static const struct row xy_mode = {UI_XY_MODE, xy_modes_w, 0, 2};
static const char *const xy_freqs_w[] = {"50", "500", "5000", NULL};
static const char *const xy_res_w[] = {"100", "1000", "2000", "10000", "100000", NULL};
static const struct row xy_freq = {UI_XY_FREQ, xy_freqs_w, 0, 2};
static const struct row xy_res = {UI_XY_RES, xy_res_w, 0, 4};
static int s_xy_mode(const scpi_req_t *req) {
    int rc = s_row(req);
    if (rc != SCPI_OK) return rc;
    return scope_ui_setting(UI_XY_MODE) == scpi_param_choice(req->params, xy_modes_w) ? SCPI_OK : ERR_STATE;  // Gen Out in use
}
#endif

static const scpi_cmd_t cmds[] = {
    {":DISPlay:CONTrol", s_cont, q_cont, (void *)M_DISP},
    {":DISPlay:CONTrol:OPTions", NULL, q_cont_opt, (void *)M_DISP},
    {":CHANnel#:CONTrol", s_cont, q_cont, (void *)M_CHAN},
    {":CHANnel#:CONTrol:OPTions", NULL, q_cont_opt, (void *)M_CHAN},
    {":ACQuire:CONTrol", s_cont, q_cont, (void *)M_ACQ},
    {":ACQuire:CONTrol:OPTions", NULL, q_cont_opt, (void *)M_ACQ},
    {":MEASure:CONTrol", s_cont, q_cont, (void *)M_MEAS},
    {":MEASure:CONTrol:OPTions", NULL, q_cont_opt, (void *)M_MEAS},
    {":SYSTem:DMM:CONTrol", s_cont, q_cont, (void *)M_DMM},
    {":SYSTem:DMM:CONTrol:OPTions", NULL, q_cont_opt, (void *)M_DMM},
    {":ANALyze:ACTion", s_act, NULL, NULL},
    {":ACQuire:TYPE", s_row, q_row, (void *)&acq_type},
    {":ACQuire:COUNt", s_count, q_count, NULL},
    {":ACQuire:MODE", s_mode, q_mode, NULL},
    {":TRIGger:OUTPut", s_out, q_out, (void *)OUT_TO},
    {":TRIGger:OUTPut:SIGNal", s_out, q_out, (void *)OUT_SIGNAL},
    {":TRIGger:OUTPut:POLarity", s_out, q_out, (void *)OUT_POL},
    {":TRIGger:OUTPut:WIDTh", s_out_width, q_out_width, NULL},
    {":TRIGger:OUTPut:LEVel", s_out_level, q_out_level, NULL},
    {":ACQuire:SEGMented:COUNt", s_seg_count, q_seg, (void *)0},
    {":ACQuire:SEGMented:INDex", s_seg_index, q_seg, (void *)2},
    {":ACQuire:SEGMented:ANALyze", s_seg_all, NULL, NULL},
    {":WAVeform:SEGMented:COUNt", NULL, q_seg, (void *)1},
    {":WAVeform:SEGMented:TTAG", NULL, q_seg_time, NULL},
    {":TIMebase:REFerence", s_row, q_row, (void *)&tb_tref},
    {":TIMebase:VERNier", s_row, q_row, (void *)&tb_fine},
    {":CHANnel#:VERNier", s_vern, q_vern, NULL},
    {":MEASure:SOURce", s_row, q_row, (void *)&meas_source},
    {":MEASure:DISPlay", s_row, q_row, (void *)&meas_display},
    {":MEASure:SHOW", s_show, q_show, NULL},
    {":SYSTem:BEEPer", s_row, q_row, (void *)&beeper},
    {":SAVe:SHOT:SINGle", s_row, q_row, (void *)&single_save},
#ifdef BOARD_HDS242S_V12
    {":FFT:DISPlay", s_row, q_row, (void *)&fft_show},
    {":FFT:SOURce", s_row, q_row, (void *)&fft_source},
    {":FFT:WINDow", s_row, q_row, (void *)&fft_window},
    {":FFT:UNIT", s_row, q_row, (void *)&fft_unit},
    {":FFT:MARKer", s_row, q_row, (void *)&fft_marker},
    {":FFT:POINts", s_fft_points, q_fft_points, NULL},
    {":FFT:REFerence", s_fft_ref, q_fft_top, NULL},
    {":FFT:RANGe", s_fft_range, q_fft_top, NULL},
    {":FFT:PEAK", NULL, q_fft_peak, NULL},
    {":FFT:MARKer:DATA", NULL, q_fft_peak, (void *)1},
    {":FFT:INFO", NULL, q_fft_info, NULL},
    {":XY:DISPlay", s_xy_mode, q_row, (void *)&xy_mode},
    {":XY:FREQuency", s_row, q_row, (void *)&xy_freq},
    {":XY:RESistor", s_row, q_row, (void *)&xy_res},
#endif
};

void menu_scpi_register(void) {
    SCPI_REGISTER(cmds);
    power_scpi_rows(scope_ui_setting, scope_ui_set_setting);  // SYST:SET "scope.appearance.scheme", "scope.decoder.view"
}
