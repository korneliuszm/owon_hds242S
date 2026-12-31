// The meter over SCPI in OpenOSC's names (its DMM profile's CONF:*, FUNC?, AUTO, RANG, MEAS?, READ? and SYST:DMM:*), on
// meter.c; our own additions only where OpenOSC has none. Replies and codes as OpenOSC (docs/scpi.md "Meter"): readings in
// SI, overload 1E+9, no reading NAN with -230.
#include "meter_scpi.h"

#include <stddef.h>
#include <string.h>

#include "board.h"
#include "meter.h"
#include "meter_ui.h"
#include "meterclamp.h"
#include "scpi.h"

#define ERR_STATE -221
#define ERR_RANGE -222
#define ERR_NO_DATA -230
#define ERR_HARDWARE -241
#define READ_WAIT_MS 2000U  // READ?: the longest wait for the next frame

static void num(scpi_out_t *out, double v) {  // NaN as OpenOSC's NAN (scpi_out_sci gives 9.91e+37)
    if (__builtin_isnan(v)) scpi_out_str(out, "NAN");
    else scpi_out_sci(out, v, 6);
}

static int nan_reply(scpi_out_t *out, int err) {
    scpi_out_str(out, "NAN");
    scpi_error_push(err);
    return SCPI_OK;
}

// --- function ------------------------------------------------------------------------------------------------

static const struct {
    const char *pattern;
    enum meter_func f;
} conf[] = {
    {"CONFigure:VOLTage:DC", METER_DCV},  {"CONFigure:VOLTage:AC", METER_ACV},  {"CONFigure:MVOLtage:DC", METER_DCMV},
    {"CONFigure:MVOLtage:AC", METER_ACMV}, {"CONFigure:CURRent:DC", METER_DCA},  {"CONFigure:CURRent:AC", METER_ACA},
    {"CONFigure:MCURrent:DC", METER_DCMA}, {"CONFigure:MCURrent:AC", METER_ACMA}, {"CONFigure:RESistance", METER_OHM},
    {"CONFigure:CONTinuity", METER_CONT}, {"CONFigure:DIODe", METER_DIODE},     {"CONFigure:CAPacitance", METER_CAP},
};

// A SCPI command is an explicit request, so it may enter current (owner, 2026-11-29)
static int select_func(enum meter_func f) {
    if (meter_target() == f) return SCPI_OK;
    return meter_select(f, true) ? SCPI_OK : ERR_STATE;  // refused off the meter screen
}

static int s_conf(const scpi_req_t *req) {
    if (req->params[0]) return SCPI_ERR_PARAM_NOT_ALLOWED;
    int e = select_func(conf[(intptr_t)req->ctx].f);
    if (!e) meter_ui_set_loop(false);  // CONF:MCUR:DC from the loop: mA DC's own view
    return e;
}

// CONF:LOOP (OpenOSC b8a6df53): the 4-20 mA loop, a view of mA DC; as CONF:MCUR, an explicit request for current
static int s_conf_loop(const scpi_req_t *req) {
    if (req->params[0]) return SCPI_ERR_PARAM_NOT_ALLOWED;
    int e = select_func(METER_DCMA);
    if (!e) meter_ui_set_loop(true);
    return e;
}

// CONF:BATTery (ours): the battery test, a view of DC V
static int s_conf_battery(const scpi_req_t *req) {
    if (req->params[0]) return SCPI_ERR_PARAM_NOT_ALLOWED;
    int e = select_func(METER_DCV);
    if (e) return e;
    return meter_ui_set_battery(true) ? SCPI_OK : ERR_STATE;
}

// OpenOSC's function index (SYST:DMM:RES? field 1, zoyi_gui's DMM page): its dmm::Function order
static int func_code(enum meter_func f) {
    static const int8_t code[METER_FUNC_COUNT] = {
        [METER_DCV] = 0, [METER_ACV] = 1, [METER_OHM] = 2, [METER_CONT] = 3, [METER_DIODE] = 4, [METER_CAP] = 5,
        [METER_DCA] = 6, [METER_ACA] = 7, [METER_DCMV] = 8, [METER_ACMV] = 9, [METER_DCMA] = 10, [METER_ACMA] = 11,
        [METER_FREQ] = 1,
    };
    if (f == METER_DCMA && meter_ui_loop()) return 14;  // OpenOSC's code for the loop
    if (meter_ui_clamp_in(f)) return f == METER_ACV || f == METER_ACMV ? 7 : 6;  // a current clamp reads as DC or AC A
    return f < METER_FUNC_COUNT ? code[f] : 13;
}

// FUNC?: OpenOSC's names; mV and mA are the volts and current functions, frequency is AC volts with FUNC2 FREQ
static int q_func(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const names[] = {"VOLT", "VOLT AC", "RES", "CONT", "DIOD", "CAP", "CURR", "CURR AC",
                                        "VOLT", "VOLT AC", "CURR", "CURR AC", "", "", "LOOP"};
    int c = func_code(meter_target());
    if (c == 12 || c == 13) return nan_reply(out, ERR_NO_DATA);
    scpi_out_str(out, "\"");
    scpi_out_str(out, names[c]);
    scpi_out_str(out, "\"");
    return SCPI_OK;
}

// FUNC2 FREQuency|NONE: U15's frequency on AC volts (our METER_FREQ replaces the volts reading: MEAS2? has the frequency)
static int s_func2(const scpi_req_t *req) {
    static const char *const words[] = {"FREQuency", "NONE", NULL};
    int c = scpi_param_choice(req->params, words);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    enum meter_func t = meter_target();
    if (c == 1) return t == METER_FREQ ? select_func(METER_ACV) : SCPI_OK;
    if (!meter_freq_enabled()) return ERR_HARDWARE;
    if (t != METER_ACV && t != METER_FREQ) return ERR_STATE;
    return select_func(METER_FREQ);
}

static int q_func2(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, meter_target() == METER_FREQ ? "\"FREQ\"" : "\"NONe\"");
    return SCPI_OK;
}

// --- range -----------------------------------------------------------------------------------------------------

// The table a function's RANG indices count in: volts include the mV range as their first (it is a function of its own)
static enum meter_func range_table(enum meter_func t) {
    return t == METER_DCMV ? METER_DCV : t == METER_ACMV ? METER_ACV : t;
}

#define has_ranges meterfmt_has_ranges

// mV, mA and A have one range each, as functions of their own (RANG in mV still counts in the volts table)
static bool one_range(enum meter_func f) { return f == METER_DCMV || f == METER_ACMV || meterfmt_is_current(f); }

static int s_auto(const scpi_req_t *req) {
    bool on = true;
    if (req->params[0] && !scpi_param_bool(req->params, &on)) return SCPI_ERR_DATA_TYPE;
    enum meter_func t = meter_target();
    if (!has_ranges(t) && !(on && t == METER_CAP)) return ERR_STATE;  // capacitance is always in autorange
    return (on ? meter_autorange() : meter_manual()) ? SCPI_OK : ERR_STATE;
}

static int q_auto(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_reading r;
    if (!meter_latest(&r)) return nan_reply(out, ERR_NO_DATA);
    scpi_out_int(out, r.d.autorange);
    return SCPI_OK;
}

// RANG <n>: the function's n-th range (1-based; in volts 1 is the mV range); current is chosen by CONF:CURR or CONF:MCUR
static int s_rang(const scpi_req_t *req) {
    long n;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(req->params, &n)) return SCPI_ERR_DATA_TYPE;
    enum meter_func t = meter_target(), tab = range_table(t);
    if (!has_ranges(t)) return ERR_STATE;
    if (n < 1 || n > 8 || !meterfmt_range_label(tab, (uint8_t)(n - 1))) return ERR_RANGE;
    if (tab == METER_DCV || tab == METER_ACV) {
        bool ac = tab == METER_ACV;
        if (n == 1) return select_func(ac ? METER_ACMV : METER_DCMV);
        int e = select_func(ac ? METER_ACV : METER_DCV);
        if (e) return e;
    }
    return meter_seek_range((uint8_t)(n - 1)) ? SCPI_OK : ERR_STATE;
}

static unsigned range_index(const struct meter_reading *r) {  // 1-based, 0 when not known
    enum meter_func f = r->d.func;
    if (one_range(f)) return 1;  // whatever the frame's number: U15 sends 1 in A
    if (f >= METER_FUNC_COUNT || !meterfmt_range_label(range_table(f), r->d.range)) return 0;
    return r->d.range + 1U;
}

static int q_rang(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_reading r;
    unsigned i;
    if (!meter_latest(&r) || !(i = range_index(&r))) return nan_reply(out, ERR_NO_DATA);
    scpi_out_int(out, (long)i);
    return SCPI_OK;
}

// A label's full scale in SI: "200mV" 0.2, "2kΩ" 2000, "20nF" 2e-8, "10A" 10
static double full_scale(const char *label) {
    double v = 0;
    const char *p = label;
    for (; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
    static const char prefixes[] = "pnumkM";
    static const double mult[] = {1e-12, 1e-9, 1e-6, 1e-3, 1e3, 1e6};
    const char *q = strchr(prefixes, *p);
    if (*p && q) v *= mult[q - prefixes];
    else if ((unsigned char)p[0] == 0xC2 && (unsigned char)p[1] == 0xB5) v *= 1e-6;  // the micro sign
    return v;
}

// SYST:DMM:RANG:LIST? -> <count>,<full scale 1>,... of the present function's ranges, SI. As OpenOSC's, mV, mA and A list
// their own only: its panel knows mV from V and mA from A by it, as FUNC? names both alike. In amperes with a clamp
static int q_rang_list(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    enum meter_func t = meter_target(), tab = range_table(t);
    unsigned n = 0;
    int32_t clamp = meter_ui_clamp_in(t);
    double k = clamp ? meterclamp_per_volt(clamp) : 1.0;
    if (one_range(t)) tab = t, n = 1;
    else while (has_ranges(t) && n < 8U && meterfmt_range_label(tab, (uint8_t)n)) n++;
    scpi_out_int(out, (long)n);
    for (unsigned i = 0; i < n; i++) {
        scpi_out_str(out, ",");
        num(out, k * full_scale(meterfmt_range_label(tab, (uint8_t)i)));
    }
    return SCPI_OK;
}

static int s_rate(const scpi_req_t *req) {
    static const char *const words[] = {"F", NULL};
    return scpi_param_choice(req->params, words) == 0 ? SCPI_OK : SCPI_ERR_ILLEGAL_VALUE;
}

// --- readings --------------------------------------------------------------------------------------------------

// MEAS?, MEAS1?, FETC?: the reading shown (hold freezes it, relative offsets it)
static int q_meas(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_session s;
    meter_ui_session(&s);
    if (!s.have || meter_link() != METER_LINK_OK) return nan_reply(out, ERR_NO_DATA);
    if (s.func == METER_FREQ) return nan_reply(out, ERR_NO_DATA);  // the volts are not read meanwhile: MEAS2?
    if (s.ol) {
        scpi_out_str(out, "1E+9");  // OpenOSC's (Owon's) overload
        return SCPI_OK;
    }
    num(out, s.shown);
    return SCPI_OK;
}

// MEAS2?: the frequency on AC volts (FUNC2 FREQ), else NON as OpenOSC
static int q_meas2(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_session s;
    meter_ui_session(&s);
    if (s.func != METER_FREQ || !s.have || s.ol) {
        scpi_out_str(out, "NON");
        return SCPI_OK;
    }
    num(out, s.shown);
    return SCPI_OK;
}

// READ?: the next frame's reading, up to 2 s (the loop's meter work runs meanwhile; a frame comes about every 33 ms)
static int q_read(const scpi_req_t *req, scpi_out_t *out) {
    struct meter_session s;
    meter_ui_session(&s);
    if (s.hold || s.held) return nan_reply(out, ERR_STATE);
    struct meter_reading r;
    bool had = meter_latest(&r);
    uint32_t seq = had ? r.seq : 0, t0 = board_millis();
    for (;;) {  // a frame newer than the one present at the request
        if (meter_latest(&r) && (!had || r.seq != seq)) break;
        if (board_millis() - t0 >= READ_WAIT_MS) return nan_reply(out, ERR_NO_DATA);
        meter_poll();
        board_watchdog_feed();
    }
    return q_meas(req, out);
}

// SYST:DMM:PACK? the newest U15 frame (bytes 1-9) in hex
static int q_packet(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_reading r;
    if (!meter_latest(&r)) return nan_reply(out, ERR_NO_DATA);
    char hex[2 * METER_FRAME_LEN + 1];
    for (unsigned i = 0; i < METER_FRAME_LEN; i++) {
        hex[2 * i] = "0123456789ABCDEF"[r.raw[i] >> 4];
        hex[2 * i + 1] = "0123456789ABCDEF"[r.raw[i] & 15U];
    }
    hex[sizeof hex - 1] = 0;
    scpi_out_str(out, hex);
    return SCPI_OK;
}

static int quantity(enum meter_func f) {  // OpenOSC's Quantity: 1 V, 2 A, 3 ohm, 4 F, 5 Hz (6 degC: no thermocouple here)
    static const uint8_t q[] = {[BASE_V] = 1, [BASE_A] = 2, [BASE_OHM] = 3, [BASE_F] = 4, [BASE_HZ] = 5};
    if (meter_ui_clamp_in(f)) return q[BASE_A];
    return f < METER_FUNC_COUNT ? q[meterfmt_func_base(f)] : 0;
}

// SYST:DMM:RES? -> function,primary,health,secondary,secondary quantity,range,auto,hold,relative,sequence,time (OpenOSC's
// fields; health 0 ok, 1 no data, 6 overload, 7 stale; time: of this reply, in us)
static int q_result(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_session s;
    struct meter_reading r;
    meter_ui_session(&s);
    bool have = meter_latest(&r);
    enum meter_func f = s.have ? s.func : meter_target();
    bool freq = f == METER_FREQ, stale = meter_link() != METER_LINK_OK;
    int health = !have || !s.have ? 1 : stale ? 7 : s.ol ? 6 : 0;
    double nan = __builtin_nan("");
    scpi_out_int(out, func_code(f));
    scpi_out_str(out, ",");
    num(out, health == 0 && !freq ? s.shown : nan);
    scpi_out_str(out, ",");
    scpi_out_int(out, health);
    scpi_out_str(out, ",");
    num(out, freq && health == 0 ? s.shown : nan);
    scpi_out_str(out, freq ? ",5," : ",0,");
    scpi_out_int(out, have ? (long)range_index(&r) : 0);
    scpi_out_str(out, ",");
    scpi_out_int(out, have ? (long)r.d.autorange : -1);
    scpi_out_str(out, (s.hold || s.held) ? ",1," : ",0,");
    scpi_out_int(out, s.rel);
    scpi_out_str(out, ",");
    scpi_out_int(out, have ? (long)r.seq : 0);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)(board_millis() * 1000UL));
    return SCPI_OK;
}

// --- hold, relative, statistics -------------------------------------------------------------------------------

static int s_hold(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    if (req->ctx) return meter_rel(on) ? SCPI_OK : ERR_STATE;  // nothing to be relative to
    meter_hold(on);
    return SCPI_OK;
}

static int q_hold(const scpi_req_t *req, scpi_out_t *out) {
    struct meter_session s;
    meter_ui_session(&s);
    scpi_out_int(out, req->ctx ? s.rel : (s.hold || s.held));
    return SCPI_OK;
}

// SYST:DMM:HOLD:MODE MANual|AUTO (OpenOSC's DELayed and STABle are not built: -221)
static int s_hold_mode(const scpi_req_t *req) {
    static const char *const words[] = {"MANual", "AUTO", "DELayed", "STABle", NULL};
    int c = scpi_param_choice(req->params, words);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (c > 1) return ERR_STATE;
    meter_autohold(c == 1);
    return SCPI_OK;
}

static int q_hold_mode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_session s;
    meter_ui_session(&s);
    scpi_out_str(out, s.autohold ? "AUTO" : "MAN");
    return SCPI_OK;
}

// SYST:DMM:STAT? -> count,min,max,average,quantity,sequence (NAN without readings)
static int q_stats(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct meter_session s;
    struct meter_reading r;
    meter_ui_session(&s);
    double nan = __builtin_nan("");
    scpi_out_int(out, (long)s.n);
    scpi_out_str(out, ",");
    num(out, s.n ? s.min : nan);
    scpi_out_str(out, ",");
    num(out, s.n ? s.max : nan);
    scpi_out_str(out, ",");
    num(out, s.n ? meterfmt_session_avg(&s) : nan);
    scpi_out_str(out, ",");
    scpi_out_int(out, quantity(s.have ? s.func : meter_target()));
    scpi_out_str(out, ",");
    scpi_out_int(out, meter_latest(&r) ? (long)r.seq : 0);
    return SCPI_OK;
}

static int s_stats_reset(const scpi_req_t *req) {
    (void)req;
    meter_clear_stats();
    return SCPI_OK;
}

static int number(const scpi_req_t *req, double *v) {
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    return scpi_param_number(req->params, v, NULL) ? SCPI_OK : SCPI_ERR_DATA_TYPE;
}

// Ours: the meter trend's span in seconds, 10, 60, 600 or 3600 (the trend view's Left/Right)
static const long span_s[METER_SPANS] = {10, 60, 600, 3600};

static int s_trend_span(const scpi_req_t *req) {
    double v;
    int e = number(req, &v);
    if (e) return e;
    for (unsigned i = 0; i < METER_SPANS; i++) {
        if (v == (double)span_s[i]) {
            meter_ui_set_trend_span((uint8_t)i);
            return SCPI_OK;
        }
    }
    return ERR_RANGE;
}

static int q_trend_span(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, span_s[meter_ui_trend_span() % METER_SPANS]);
    return SCPI_OK;
}

// Settings > Meter's two toggles (ours): ctx 0 the trend graph, 1 the debug line
static int s_meter_flag(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (req->ctx) meter_ui_set_debug(on);
    else meter_ui_show_trend(on);
    return SCPI_OK;
}

static int q_meter_flag(const scpi_req_t *req, scpi_out_t *out) {
    scpi_out_int(out, req->ctx ? meter_ui_debug() : meter_ui_trend_shown());
    return SCPI_OK;
}

#define CONF(i) {conf[i].pattern, s_conf, NULL, (void *)(i)}

// Registered as they are and as DMM:<command> (OpenOSC's prefix, which its panel sends): one table, so both forms
// take one path and one set of refusals
static const scpi_cmd_t profile[] = {
    CONF(0), CONF(1), CONF(2), CONF(3), CONF(4), CONF(5), CONF(6), CONF(7), CONF(8), CONF(9), CONF(10), CONF(11),
    {"CONFigure:LOOP", s_conf_loop, NULL, NULL},
    {"CONFigure:BATTery", s_conf_battery, NULL, NULL},
    {"FUNCtion", NULL, q_func, NULL},
    {"AUTO", s_auto, q_auto, NULL},  // registered before the scope's AUToscale: AUTO is a prefix of its long form
    {"RANGe", s_rang, q_rang, NULL},
    {"RATE", s_rate, NULL, (void *)"F"},
    {"MEASure", NULL, q_meas, NULL},
    {"MEAS1", NULL, q_meas, NULL},
    {"FETCh", NULL, q_meas, NULL},
    {"MEAS2", NULL, q_meas2, NULL},
    {"READ", NULL, q_read, NULL},
};

static const scpi_cmd_t cmds[] = {
    // Not as DMM:FUNC2: the panel sends DMM:FUNC2 FREQ unasked at every config read, for OpenOSC's frequency beside the
    // volts; ours replaces them, so AC volts would leave the screen
    {"FUNC2", s_func2, q_func2, NULL},
    {":SYSTem:DMM:RESult", NULL, q_result, NULL},
    {":SYSTem:DMM:RANGe:LIST", NULL, q_rang_list, NULL},
    {":SYSTem:DMM:PACKet", NULL, q_packet, NULL},
    {":SYSTem:DMM:HOLD", s_hold, q_hold, NULL},
    {":SYSTem:DMM:HOLD:MODE", s_hold_mode, q_hold_mode, NULL},
    {":SYSTem:DMM:RELative", s_hold, q_hold, (void *)1},
    {":SYSTem:DMM:STATistics", NULL, q_stats, NULL},
    {":SYSTem:DMM:STATistics:RESet", s_stats_reset, NULL, NULL},
    {":SYSTem:DMM:TRENd:SPAN", s_trend_span, q_trend_span, NULL},
    {":SYSTem:DMM:TRENd:DISPlay", s_meter_flag, q_meter_flag, (void *)0},
    {":SYSTem:DMM:DEBug", s_meter_flag, q_meter_flag, (void *)1},
};

void meter_scpi_register(void) {
    SCPI_REGISTER(profile);
    scpi_register_prefixed("DMM:", profile, sizeof profile / sizeof profile[0]);
    SCPI_REGISTER(cmds);
}
