#include "zoyi_scpi.h"

#include <string.h>

#include "board.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "hot.h"
#include "uart_scpi.h"
#include "keyev.h"
#include "keys.h"
#include "modes.h"
#include "oscfmt.h"
#include "res.h"
#include "scope.h"
#include "scpi.h"
#include "timebase.h"
#include "usb.h"
#include "wav_calc.h"

#define NO_HEADER -113
#define ERR_STATE -221      // not possible in the current state
#define ERR_RANGE -222      // a value outside its range
#define ERR_NO_DATA -230
#define ERR_HARDWARE -241   // the hardware has no such thing

// The waveform session, as OpenOSC keeps it for a link: source, window, point reduction. One for all links: a second client
// would change the first's window, as the buffer is one too.
static struct {
    uint8_t source;
    uint32_t star, stop, poin;
    bool peak;
    uint32_t seq;
    uint8_t ese;
    const char *version;
    volatile uint32_t *inject_key;
} Z = {.source = 1, .version = "0"};

static bool is_ch(int c) { return c == 1 || c == 2; }
static int chan(const scpi_req_t *req) { return req->nsuffix && is_ch(req->suffix[0]) ? req->suffix[0] : 0; }

// A query that has no answer: NAN and the error that says why, as OpenOSC
static int reply_nan(scpi_out_t *out, int err) {
    scpi_out_str(out, "NAN");
    scpi_error_push(err);
    return SCPI_OK;
}

static int q_nan(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    return reply_nan(out, NO_HEADER);
}

static int q_text(const scpi_req_t *req, scpi_out_t *out) {
    scpi_out_str(out, (const char *)req->ctx);
    return SCPI_OK;
}

static int q_int(const scpi_req_t *req, scpi_out_t *out) {
    scpi_out_int(out, (long)(intptr_t)req->ctx);
    return SCPI_OK;
}

// A setting that has one value only: accepting it is fine, any other is refused
SLOW static int s_only(const scpi_req_t *req) {
    const char *const choices[] = {(const char *)req->ctx, NULL};
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    return scpi_param_choice(req->params, choices) == 0 ? SCPI_OK : SCPI_ERR_ILLEGAL_VALUE;
}

// --- system --------------------------------------------------------------------------------------------------

// OpenOSC's capability line (its docs/SCPI_DESKTOP.md): 2 inputs, 8000 points, interleave by timebase, no parallel
// screens, no OpenOSC upload or install; GEN and DMM left out (neither value fits). zoyi_gui shows panels by DATA and CAL.
// FW is our version; OPENOSC= (ours) the OpenOSC command level we answer (scpi.h).
static int q_cap(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "MODEL=HDS25S,FW=");
    scpi_out_str(out, Z.version);
    scpi_out_str(out, ",OPENOSC=" OPENOSC_LEVEL ",CHAN=2,REC=8000,INTL=AUTO,PAR=0,UPL=0,INST=0,DATA=WAVE;ENV;VIEW;MEAS;DEC;CONT;MENU;FILES;CLOCK;VWARN;RSSI;REF,CAL=ZERO");
    return SCPI_OK;
}

// OpenOSC's `wifi,ble,apClients` in dBm. No Wi-Fi; the BLE level comes from the bridge, which appends it to a host's line
// (bridge/main/rssitag.h); without it (USB, an older bridge, no level) NAN, as OpenOSC with its module unavailable.
static int q_rssi(const scpi_req_t *req, scpi_out_t *out) {
    long dbm;
    bool ble = scpi_param_long(req->params, &dbm) && dbm <= 0 && dbm >= -127;
    scpi_out_str(out, "NAN,");
    if (ble) scpi_out_int(out, dbm);
    else scpi_out_str(out, "NAN");
    scpi_out_str(out, ",0");
    return SCPI_OK;
}

// OpenOSC's Wireless Module buzzer (OpenOSC 5fb025e): no module and no tone control here (the beeper is on or off), so
// `?` reads `0,0` (not available, not playing), as OpenOSC without a module. A melody is checked as OpenOSC checks it
// (pairs of Hz 0 or 100-8000 and ms 10-5000, 16 at most; -109 none, -104 malformed, -222 out of range), then refused
// -221 as OpenOSC refuses it with no module; so is :STOP
#define BUZZ_NOTES 16

SLOW static int s_buzz(const scpi_req_t *req) {
    const char *p = req->params;
    if (!*p) return SCPI_ERR_MISSING_PARAM;
    for (unsigned n = 0;; n++) {
        char tok[12];
        long hz, ms;
        if (n == BUZZ_NOTES) return ERR_RANGE;
        if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &hz) || p[-1] != ',' ||
            !scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &ms) || hz < 0 || hz > 65535 || ms < 0 ||
            ms > 65535)
            return SCPI_ERR_DATA_TYPE;
        if ((hz && (hz < 100 || hz > 8000)) || ms < 10 || ms > 5000) return ERR_RANGE;
        if (!*p) return p[-1] == ',' ? SCPI_ERR_DATA_TYPE : ERR_STATE;
    }
}

static int q_buzz(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "0,0");
    return SCPI_OK;
}

SLOW static int s_buzz_stop(const scpi_req_t *req) { return req->params[0] ? SCPI_ERR_PARAM_NOT_ALLOWED : ERR_STATE; }

static const char *const mode_names[] = {"SCOP", "DMM", "GEN"};

static int q_mode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, mode_names[modes_current()]);
    return SCPI_OK;
}

SLOW static int s_mode(const scpi_req_t *req) {
    static const char *const choices[] = {"SCOPe", "DMM", "GENerator", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return modes_set((enum app_mode)c, board_millis()) ? SCPI_OK : ERR_STATE;  // GENerator where none is fitted
}

// Parallel use of the screens and the remote lock are not built: they read 0, and only OFF is accepted
SLOW static int s_off_only(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    return on ? ERR_STATE : SCPI_OK;
}

SLOW static int s_ese(const scpi_req_t *req) {
    long v;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v < 0 || v > 255) return ERR_RANGE;
    Z.ese = (uint8_t)v;
    return SCPI_OK;
}

static int q_ese(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, Z.ese);
    return SCPI_OK;
}

static int q_esr(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, scpi_esr_take());
    return SCPI_OK;
}

static int q_stb(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, scpi_stb(Z.ese));
    return SCPI_OK;
}

SLOW static int s_none(const scpi_req_t *req) {
    (void)req;
    return SCPI_OK;
}

// --- the counter: MEAS:FCNT? of the trigger source, CHAN<n>:FCNT? of a channel, and its quality ------------------

static int counter_channel(const scpi_req_t *req) {
    if (req->nsuffix) return chan(req);
    struct scope_trigger t;
    scope_trigger(&t);
    return t.source == 2 ? 2 : 1;
}

static int q_fcnt(const scpi_req_t *req, scpi_out_t *out) {
    int c = counter_channel(req);
    if (!c) return SCPI_ERR_UNDEFINED_HEADER;  // CHAN3 and the like
    struct scope_meas m;
    scope_measure(c, &m);
    double hz;
    const char *quality;
    unsigned group;
    if (!m.on || !oscfmt_counter(&m, &hz, &quality, &group)) return reply_nan(out, ERR_NO_DATA);
    if (req->ctx) {  // the quality form
        scpi_out_str(out, quality);
        scpi_out_str(out, ",");
        scpi_out_int(out, (long)group);
    } else {
        scpi_out_sci(out, hz, 6);
    }
    return SCPI_OK;
}

// --- run control ---------------------------------------------------------------------------------------------

SLOW static int s_run(const scpi_req_t *req) {
    modes_scope_run(req->ctx != NULL);
    return SCPI_OK;
}

SLOW static int s_single(const scpi_req_t *req) {
    (void)req;
    if (modes_current() != MODE_SCOPE) return ERR_STATE;
    scope_set_sweep(SCOPE_SWEEP_SINGLE);  // also starts the acquisition
    return SCPI_OK;
}

SLOW static int s_auto(const scpi_req_t *req) {
    (void)req;
    if (modes_current() != MODE_SCOPE || !Z.inject_key) return ERR_STATE;
    *Z.inject_key = (uint32_t)keyev_by_name("AUTO");  // the key, as the panel's
    return SCPI_OK;
}

SLOW static int s_force(const scpi_req_t *req) {
    (void)req;
    return scope_force_trigger() ? SCPI_OK : ERR_STATE;  // stopped: nothing to force
}

static int q_tstat(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_info si;
    scope_info(&si);
    const char *w = !si.running || si.state == SCOPE_STOP ? "STOP" : si.state == SCOPE_TRIG ? "TD" : si.state == SCOPE_READY ? "WAIT" : "AUTO";
    scpi_out_str(out, w);
    return SCPI_OK;
}

// --- timebase ------------------------------------------------------------------------------------------------

static double tb_seconds(void) {
    struct scope_info si;
    scope_info(&si);
    return timebase_seconds(si.timebase);
}

static int q_tscal(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_sci(out, tb_seconds(), 6);
    return SCPI_OK;
}

SLOW static int s_tscal(const scpi_req_t *req) {
    double v;
    if (!oscfmt_parse(req->params, "s", &v)) return SCPI_ERR_DATA_TYPE;
    if (!(v > 0)) return ERR_RANGE;
    unsigned best = 0;
    double bestr = 1e30;  // the nearest step by ratio, as OpenOSC rounds
    for (unsigned i = 0; i < scope_timebase_count(); i++) {
        double t = timebase_seconds(i), r = t > v ? t / v : v / t;
        if (r < bestr) {
            bestr = r;
            best = i;
        }
    }
    return scope_set_timebase(best) ? SCPI_OK : ERR_STATE;
}

// Columns, 25 a division on the 300-column screen: h > 0 puts the trigger left of the centre
static int q_toffs(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_sci(out, (double)scope_hoff() * tb_seconds() / 25.0, 6);
    return SCPI_OK;
}

SLOW static int s_toffs(const scpi_req_t *req) {
    double v;
    if (!oscfmt_parse(req->params, "s", &v)) return SCPI_ERR_DATA_TYPE;
    double h = v * 25.0 / tb_seconds();
    if (!(h > -2e9 && h < 2e9)) return ERR_RANGE;
    return scope_set_hoff((int32_t)oscfmt_round(h)) ? SCPI_OK : ERR_RANGE;
}

static int q_tpos(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_sci(out, 50.0 - (double)scope_hoff() / 3.0, 4);
    return SCPI_OK;
}

SLOW static int s_tpos(const scpi_req_t *req) {
    double v;
    if (!scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    if (!(v >= 0.0 && v <= 100.0)) return ERR_RANGE;
    return scope_set_hoff((int32_t)oscfmt_round((50.0 - v) * 3.0)) ? SCPI_OK : ERR_RANGE;
}

// --- channels ------------------------------------------------------------------------------------------------

// Volts a division at the probe tip
static double vdiv_of(const struct scope_channel *c) { return (double)scope_range_mv(c->range) * c->probe * 1e-3; }

static int q_disp(const scpi_req_t *req, scpi_out_t *out) {
    int ch = chan(req);
    struct scope_channel c;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    scope_channel(ch, &c);
    scpi_out_str(out, c.on ? "1" : "0");
    return SCPI_OK;
}

SLOW static int s_disp(const scpi_req_t *req) {
    int ch = chan(req);
    bool on;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    if (!scpi_param_bool(req->params, &on)) return SCPI_ERR_DATA_TYPE;
    return scope_set_display(ch, on) ? SCPI_OK : ERR_STATE;  // CH1 stays on
}

static int q_scal(const scpi_req_t *req, scpi_out_t *out) {
    int ch = chan(req);
    struct scope_channel c;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    scope_channel(ch, &c);
    scpi_out_sci(out, vdiv_of(&c), 6);
    return SCPI_OK;
}

SLOW static int s_scal(const scpi_req_t *req) {
    int ch = chan(req);
    double v;
    struct scope_channel c;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    if (!oscfmt_parse(req->params, "V", &v)) return SCPI_ERR_DATA_TYPE;
    if (!(v > 0)) return ERR_RANGE;
    scope_channel(ch, &c);
    double mv = v * 1e3 / c.probe, bestr = 1e30;  // the nearest range by ratio
    int best = -1;
    for (unsigned r = 0; r < scope_range_count(); r++) {
        if (!scope_range_settable((int)r)) continue;
        double a = (double)scope_range_mv((int)r), q = a > mv ? a / mv : mv / a;
        if (q < bestr) {
            bestr = q;
            best = (int)r;
        }
    }
    return best >= 0 && scope_set_range_ch(ch, best) ? SCPI_OK : ERR_STATE;
}

static int q_offs(const scpi_req_t *req, scpi_out_t *out) {
    int ch = chan(req);
    struct scope_channel c;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    scope_channel(ch, &c);
    scpi_out_sci(out, (double)c.pos / 25.0 * vdiv_of(&c), 6);  // the trace rides this far above the centre line
    return SCPI_OK;
}

SLOW static int s_offs(const scpi_req_t *req) {
    int ch = chan(req);
    double v;
    struct scope_channel c;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    if (!oscfmt_parse(req->params, "V", &v)) return SCPI_ERR_DATA_TYPE;
    scope_channel(ch, &c);
    long n = oscfmt_round(v / vdiv_of(&c) * 25.0);
    if (n < -100 || n > 100) return ERR_RANGE;
    return scope_set_pos(ch, (int)n) ? SCPI_OK : ERR_STATE;  // refused while stopped
}

static int q_prob(const scpi_req_t *req, scpi_out_t *out) {
    int ch = chan(req);
    struct scope_channel c;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    scope_channel(ch, &c);
    scpi_out_int(out, c.probe);
    return SCPI_OK;
}

SLOW static int s_prob(const scpi_req_t *req) {
    int ch = chan(req);
    long v;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (v != 1 && v != 10 && v != 100 && v != 1000) return SCPI_ERR_ILLEGAL_VALUE;
    return scope_set_probe(ch, (int)v) ? SCPI_OK : ERR_STATE;
}

// OpenOSC's DC and AC, and GND (the front end has it: reg 29 code 2)
static const char *const couplings[] = {"DC", "AC", "GND", NULL};

SLOW static int s_coup(const scpi_req_t *req) {
    int ch = chan(req);
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    int c = scpi_param_choice(req->params, couplings);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return scope_set_input(ch, (enum scope_input)c) ? SCPI_OK : ERR_STATE;
}

static int q_coup(const scpi_req_t *req, scpi_out_t *out) {
    int ch = chan(req);
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    struct scope_channel c;
    scope_channel(ch, &c);
    scpi_out_str(out, couplings[c.input <= SCOPE_IN_GND ? c.input : 0]);
    return SCPI_OK;
}

// Bandwidth limit (about 20 MHz): OpenOSC's command, which there accepts only OFF
SLOW static int s_bwl(const scpi_req_t *req) {
    int ch = chan(req);
    bool on;
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    return scope_set_bwl(ch, on) ? SCPI_OK : ERR_STATE;
}

static int q_bwl(const scpi_req_t *req, scpi_out_t *out) {
    int ch = chan(req);
    if (!ch) return SCPI_ERR_ILLEGAL_VALUE;
    struct scope_channel c;
    scope_channel(ch, &c);
    scpi_out_int(out, c.bwl);
    return SCPI_OK;
}

// ON auto roll (OpenOSC), OFF never; FORCe (ours) rolls from 20 ms/div, the menu's Roll. The query reads 1 unless OFF
SLOW static int s_roll(const scpi_req_t *req) {
    static const char *const force[] = {"FORCe", NULL};
    bool on;
    enum scope_roll m;
    if (scpi_param_bool(req->params, &on)) m = on ? SCOPE_ROLL_AUTO : SCOPE_ROLL_OFF;
    else if (scpi_param_choice(req->params, force) == 0) m = SCOPE_ROLL_ON;
    else return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    return scope_set_roll(m) ? SCPI_OK : ERR_STATE;
}

static int q_roll(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, scope_roll_mode() != SCOPE_ROLL_OFF);
    return SCPI_OK;
}

// --- trigger -------------------------------------------------------------------------------------------------

static int q_tsour(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, t.source == 2 ? "CHAN2" : "CHAN1");
    return SCPI_OK;
}

SLOW static int s_tsour(const scpi_req_t *req) {
    static const char *const choices[] = {"CHAN1", "CHAN2", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return scope_set_source(c + 1) ? SCPI_OK : ERR_STATE;  // CH2 needs CH2 on
}

static int q_tslop(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, t.falling ? "NEG" : "POS");
    return SCPI_OK;
}

// OpenOSC's trigger type: we have the edge trigger only, so the other types are -241 (OpenOSC's scope.cpp words)
static int q_tmode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "EDGE");
    return SCPI_OK;
}

SLOW static int s_tmode(const scpi_req_t *req) {
    static const char *const choices[] = {"EDGE", "PULSe", "RUNT", "SLOPe", "VIDeo", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return c == 0 ? SCPI_OK : ERR_HARDWARE;
}

SLOW static int s_tslop(const scpi_req_t *req) {
    static const char *const choices[] = {"POSitive", "NEGative", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    scope_set_edge(c == 1);
    return SCPI_OK;
}

static int q_tlev(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_sci(out, (double)t.level_uv * 1e-6, 6);
    return SCPI_OK;
}

SLOW static int s_tlev(const scpi_req_t *req) {
    double v;
    if (!oscfmt_parse(req->params, "V", &v)) return SCPI_ERR_DATA_TYPE;
    double uv = v * 1e6;
    if (!(uv >= -5e10 && uv <= 5e10)) return ERR_RANGE;
    scope_set_trigger_uv((int64_t)(uv < 0 ? uv - 0.5 : uv + 0.5));
    return SCPI_OK;
}

static const char *const sweep_names[] = {"AUTO", "NORM", "SING", NULL};

static int q_tswe(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, sweep_names[t.sweep]);
    return SCPI_OK;
}

SLOW static int s_tswe(const scpi_req_t *req) {
    static const char *const choices[] = {"AUTO", "NORMal", "SINGle", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    scope_set_sweep((enum scope_sweep)c);
    return SCPI_OK;
}

SLOW static int s_nrej(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    return on ? ERR_HARDWARE : SCPI_OK;  // stock has no noise reject
}

// --- acquisition telemetry -----------------------------------------------------------------------------------

static int q_srat(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_window w;
    scope_window(&w);
    scpi_out_sci(out, w.rate_hz, 6);
    return SCPI_OK;
}

static int q_mdep(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_window w;
    scope_window(&w);
    scpi_out_int(out, (long)w.len);
    return SCPI_OK;
}

SLOW static int s_mdep(const scpi_req_t *req) {
    long v;
    struct scope_window w;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    scope_window(&w);
    return v == (long)w.len ? SCPI_OK : ERR_RANGE;  // the record is the stock bitstream's, 8000 or 4000
}

// --- waveform ------------------------------------------------------------------------------------------------

SLOW static int s_wsour(const scpi_req_t *req) {
    static const char *const choices[] = {"CHANnel1", "CHANnel2", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    Z.source = (uint8_t)(c + 1);
    return SCPI_OK;
}

static int q_wsour(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, Z.source == 2 ? "CHAN2" : "CHAN1");
    return SCPI_OK;
}

SLOW static int s_wpoint(const scpi_req_t *req) {  // STAR, STOP (ctx 0, 1) and POIN (2)
    double v;
    if (!scpi_param_number(req->params, &v, NULL)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    int which = (int)(intptr_t)req->ctx;
    if (v != (double)(uint32_t)v) return ERR_RANGE;
    uint32_t n = (uint32_t)v;
    if (which < 2) {
        if (n < 1 || n > DEEP_LEN) return ERR_RANGE;
        if (which == 0) Z.star = n;
        else Z.stop = n;
    } else {
        if ((n && n < 100) || n > DEEP_LEN) return ERR_RANGE;
        Z.poin = n;
    }
    return SCPI_OK;
}

static int q_wpoint(const scpi_req_t *req, scpi_out_t *out) {
    int which = (int)(intptr_t)req->ctx;
    struct scope_window w;
    scope_window(&w);
    scpi_out_int(out, (long)(which == 0 ? (Z.star ? Z.star : 1) : which == 1 ? (Z.stop ? Z.stop : w.len) : Z.poin));
    return SCPI_OK;
}

SLOW static int s_wmode(const scpi_req_t *req) {
    static const char *const choices[] = {"STRide", "PEAK", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    Z.peak = c == 1;
    return SCPI_OK;
}

static int q_wmode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, Z.peak ? "PEAK" : "STR");
    return SCPI_OK;
}

static bool running(void) {
    struct scope_info si;
    scope_info(&si);
    return si.running && si.state != SCOPE_STOP;
}

// --- the record lease (OpenOSC's scpi/engine.cpp frame(), waveform.cpp; docs/scpi.md "One record") ------------------
// The first read takes the newest record; PRE?, DATA?, SEQ?, MEAS? of either channel then read that one, until WAV:SNAP,
// PRE? again on a channel, FRAM?/ENV?/VIEW?, a set command, a key or LEASE_IDLE_MS without a read. Running, the
// acquisition is paused meanwhile (scope_pause), as OpenOSC's lease holds its capture. WAV:SEQ? numbers the records.
#define LEASE_IDLE_MS 2000U  // OpenOSC's is 10 s; the scope's own trace stands still while one is held
#define LEASE_FRAME_MS 10000U  // while a frame's second channel is owed: a host that stopped reading ends it too
#define LEASE_WAIT_MS 1000U  // the longest a read waits for a record newer than the last restart, as OpenOSC's

static struct {
    bool on, held;   // a record is leased; the acquisition paused for it (else the scope is stopped)
    uint8_t pre;     // the channels whose PRE? answered under this lease (bit ch - 1)
    uint32_t at;     // the last read of it
    uint32_t stops;  // scope_info.stops of the stopped record last leased
} L;

// A whole record after the acquisition's last restart: its length and an eighth, plus 5 ms; rolling, at once
static uint32_t fresh_ms(void) {
    struct scope_window w;
    scope_window(&w);
    if (w.roll || !(w.rate_hz > 0)) return 0;
    float rec_ms = (float)w.len * 1000.0f / (float)w.rate_hz;
    return (uint32_t)(rec_ms * 1.125f) + 5U;
}

static void lease_drop(void) {
    if (L.on && L.held && modes_current() == MODE_SCOPE) deep_resume(true);  // off the scope screen: scope_resume's
    L.on = L.held = false;
    L.pre = 0;
}

// The leased record, or the newest: 0, or the error the read answers NAN with. Running, the record must have begun
// after the last restart (a full setup: a setting, a Run, the end of a lease), waited for here up to LEASE_WAIT_MS;
// a key pressed meanwhile ends the wait, so the main loop sees it.
static int lease_take(void) {
    if (L.on && (L.held ? scope_paused() : !running())) {  // else Run, Stop or a sweep change ended it meanwhile
        L.at = board_millis();
        return 0;
    }
    L.on = L.held = false;
    L.pre = 0;
    if (modes_current() != MODE_SCOPE) return ERR_NO_DATA;
    if (!res_acq_may_hold()) return ERR_STATE;
    struct scope_info si;
    scope_info(&si);
    if (si.running && si.state != SCOPE_STOP) {
        uint32_t need = fresh_ms(), gone = board_millis() - si.setup_ms;
        if (gone < need && need - gone > LEASE_WAIT_MS) return ERR_NO_DATA;
        while (board_millis() - si.setup_ms < need) {
            if (keys_code() != KEYS_IDLE) return ERR_NO_DATA;
            board_watchdog_feed();
            uart_link_poll();  // the bridge's bytes into the line queue: its ring holds 14 ms
            scope_relay_poll();  // a range change's relay pulse ends on time
        }
        if (!deep_hold()) return ERR_NO_DATA;
        L.held = true;
        Z.seq++;
    } else if (si.stops != L.stops) {  // another stopped record: a Stop, a finished Single
        L.stops = si.stops;
        Z.seq++;
    }
    L.on = true;
    L.at = board_millis();
    return 0;
}

// OpenOSC's apply(): a setting ends the lease, before it acts. The waveform session's own and the common commands don't.
// Nor do STOP (scope_run ends the pause and keeps the held record; a restart first would leave it half refilled) and an
// injected key (main.c key_event decides when it acts).
static void before_set(const char *pattern) {
    if (strcmp(pattern, "STOP") == 0 || strcmp(pattern, ":KEY") == 0 || strcmp(pattern, ":SYSTem:KEY") == 0) return;
    if (pattern[0] != '*' && strncmp(pattern, ":WAVeform:", 10) != 0) lease_drop();
}

void zoyi_scpi_release(void) { lease_drop(); }

SLOW static int s_snap(const scpi_req_t *req) {
    (void)req;
    lease_drop();
    return SCPI_OK;
}

static int q_seq(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (modes_current() != MODE_SCOPE) return reply_nan(out, ERR_STATE);
    int e = lease_take();
    if (e) return reply_nan(out, e);
    scpi_out_int(out, (long)Z.seq);
    return SCPI_OK;
}

// What one channel's record says to a client
struct rec {
    uint32_t len;
    double xinc, xorig, yinc, yorg;
    float rate, vdiv;
    int pos;
    bool roll;
};

static bool rec_params(int ch, struct rec *r) {
    struct scope_window w;
    struct scope_channel c;
    scope_window(&w);
    scope_channel(ch, &c);
    if (!c.on || !(w.rate_hz > 0)) return false;
    r->len = w.len;
    r->rate = (float)w.rate_hz;
    r->xinc = 1.0 / w.rate_hz;
    double at = w.roll ? 0 : w.trig;  // the trigger's sample, at the offset the record was taken with
    r->xorig = -at * r->xinc;
    c.range = c.rec_range;  // the record's counts: its V/div, not a later one
    r->vdiv = (float)vdiv_of(&c);
    r->pos = c.pos;
    r->yinc = vdiv_of(&c) * 3.0 / 80.0;
    r->yorg = (double)c.pos * 16.0 / 15.0;
    r->roll = w.roll;
    return true;
}

// "0,<type>,<points>,1,<xinc>,<xorig>,0,<yinc>,<yorg>,128", the window's own when WIN
static void put_pre(scpi_out_t *out, const struct rec *r, bool peak, uint32_t points, uint32_t stride, uint32_t first) {
    scpi_out_str(out, peak ? "0,1," : "0,0,");
    scpi_out_int(out, (long)points);
    scpi_out_str(out, ",1,");
    scpi_out_sci(out, r->xinc * stride, 9);
    scpi_out_str(out, ",");
    scpi_out_sci(out, r->xorig + r->xinc * first, 9);
    scpi_out_str(out, ",0,");
    scpi_out_sci(out, r->yinc, 9);
    scpi_out_str(out, ",");
    scpi_out_sci(out, r->yorg, 9);
    scpi_out_str(out, ",128");
}

// The scope screen's record buffer is free, and a scope to read
static bool ready(void) { return modes_current() == MODE_SCOPE && decode_scpi_ready() && !usb_tx_busy(); }

static int q_pre(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct rec r;
    uint8_t bit = (uint8_t)(1U << (Z.source - 1));
    if (L.on && (L.pre & bit)) lease_drop();  // OpenOSC: PRE? again on a channel takes a newer record
    int e = lease_take();
    if (e) return reply_nan(out, e);
    if (!rec_params(Z.source, &r)) return reply_nan(out, ERR_NO_DATA);
    L.pre |= bit;
    if (!Z.poin) {  // the whole record, whatever the window
        put_pre(out, &r, false, r.len, 1, 0);
        return SCPI_OK;
    }
    struct wav_span s = wav_span(Z.star, Z.stop, Z.poin, r.len);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    put_pre(out, &r, Z.peak && s.stride >= 2, s.sent, s.stride, s.first);
    return SCPI_OK;
}

static int q_data(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct rec r;
    if (!ready() || !rec_params(Z.source, &r)) return reply_nan(out, ERR_NO_DATA);
    struct wav_span s = wav_span(Z.star, Z.stop, Z.poin, r.len);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    bool peak = Z.peak && Z.poin && s.stride >= 2;
    int e = lease_take();
    if (e) return reply_nan(out, e);
    if (deep_read(Z.source, deep_buffer(), s.end) < 0) return reply_nan(out, ERR_NO_DATA);
    uint32_t bytes = wav_extract(deep_buffer(), (uint8_t *)deep_buffer(), &s, peak);
    scpi_out_block(out, deep_buffer(), bytes);
    return SCPI_OK;
}

// WAV:FRAM? and WAV:ENV?: "seq,channels\n", a preamble line a channel, then each channel's bytes in one block (#9, LF at its
// end). One record buffer: the first channel goes out while the second is read behind it (usb.c stream_refill), from
// the same record: the lease keeps it
static struct {
    bool active, peak;
    int ch;  // the second channel
    struct wav_span s;
    uint32_t bytes;
} F;

_Static_assert(DEEP_BUF_LEN - DEEP_LEN >= UART_REFILL_AT, "USART0's unsent rest and a whole record fit the record buffer");

static size_t frame_more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    uint8_t *b = (uint8_t *)deep_buffer();
    if (!next || !F.active) {  // dropped, or already done
        F.active = false;
        return rest_n;
    }
    F.active = false;
    L.at = board_millis();
    if (rest_n) memmove(b, rest, rest_n);
    size_t room = DEEP_BUF_LEN - rest_n;
    int n = room >= F.s.end ? deep_read(F.ch, (int8_t *)b + rest_n, F.s.end) : -1;
    if (n < 0) {  // the record was lost (or no room, which the assert above rules out): mid-scale stands in for it
        size_t fill = F.bytes < room ? F.bytes : room;
        memset(b + rest_n, 128, fill);
        *next = b;
        return rest_n + fill;
    }
    wav_extract((int8_t *)b + rest_n, b + rest_n, &F.s, F.peak);
    *next = b;
    return rest_n + F.bytes;
}

static int frame_reply(scpi_out_t *out, uint32_t start, uint32_t stop, uint32_t points, bool peak_forced) {
    struct rec r[2];
    int chs[2], nch = 0;
    if (!ready()) return reply_nan(out, ERR_NO_DATA);
    for (int ch = 1; ch <= 2; ch++) {
        if (rec_params(ch, &r[nch])) chs[nch++] = ch;
    }
    if (nch == 0) return reply_nan(out, ERR_NO_DATA);
    struct wav_span s = wav_span(start, stop, points, r[0].len);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    bool peak = (peak_forced || (Z.peak && points)) && s.stride >= 2;
    uint32_t bytes = s.sent * (peak ? 2U : 1U);
    if (peak_forced && s.stride < 2) return reply_nan(out, ERR_RANGE);
    lease_drop();  // OpenOSC: each frame is a newer record (the same one while stopped)
    int e = lease_take();
    if (e) return reply_nan(out, e);
    if (deep_read(chs[0], deep_buffer(), s.end) < 0) return reply_nan(out, ERR_NO_DATA);
    // the header: "#9" and nine digits for the length, patched when the lines are in
    scpi_out_str(out, "#9000000000");
    size_t text0 = out->len;
    scpi_out_int(out, (long)Z.seq);
    scpi_out_str(out, nch == 2 ? ",2\n" : ",1\n");
    for (int i = 0; i < nch; i++) {
        scpi_out_str(out, chs[i] == 2 ? "CHAN2," : "CHAN1,");
        put_pre(out, &r[i], peak, s.sent, s.stride, s.first);
        scpi_out_str(out, "\n");
    }
    if (out->overflow) return SCPI_ERR_TOO_MUCH_DATA;
    uint32_t total = (uint32_t)(out->len - text0) + bytes * (uint32_t)nch;
    for (int i = 10; i >= 2; i--) {
        out->buf[i] = (char)('0' + total % 10U);
        total /= 10U;
    }
    wav_extract(deep_buffer(), (uint8_t *)deep_buffer(), &s, peak);
    out->ext = (const uint8_t *)deep_buffer();
    out->ext_len = bytes;
    if (nch == 2) {
        F.active = true;
        F.ch = chs[1];
        F.s = s;
        F.peak = peak;
        F.bytes = bytes;
        out->more = frame_more;
    }
    return SCPI_OK;
}

static int q_fram(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    return frame_reply(out, Z.star, Z.stop, Z.poin, false);
}

// WAV:VIEW?: the screen readout's 300 columns as (min, max) pairs in WAV:FRAM?'s block, without the stop a record read
// needs, which blanks the trace for a moment (a panel at 20 reads/s left it blank, 2026-12-03). docs/scpi.md.
static int q_view(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    enum { COLS = SCOPE_SCREEN_POINTS / 2 };
    if (!ready()) return reply_nan(out, ERR_NO_DATA);
    struct scope_channel c[2];
    int chs[2], nch = 0;
    for (int ch = 1; ch <= 2; ch++) {
        scope_channel(ch, &c[nch]);
        if (c[nch].on) chs[nch++] = ch;
    }
    if (nch == 0) return reply_nan(out, ERR_NO_DATA);
    lease_drop();  // OpenOSC's preview lets its record go: so does ours, and the screen runs on
    int8_t *buf = deep_buffer();
    for (int i = 0; i < nch; i++) {
        int8_t *v = buf + i * SCOPE_SCREEN_POINTS;
        if (scope_read_screen(chs[i], v, SCOPE_SCREEN_POINTS) < 0) return reply_nan(out, ERR_NO_DATA);
        for (unsigned k = 0; k < COLS; k++) {  // (max, min) counts to (min, max) bytes, as a record's
            int8_t hi = v[2 * k], lo = v[2 * k + 1];
            uint8_t *b = (uint8_t *)v + 2 * k;
            b[0] = wav_byte(lo < hi ? lo : hi);
            b[1] = wav_byte(lo < hi ? hi : lo);
        }
    }
    // The time axis from the window's column-to-sample map, as the record's, from 100 ns/div; faster, where a column is
    // under a sample, the trigger at column 150 - h. Both within a column of the edge on the loopback (tools/viewcheck.py)
    struct scope_window w;
    scope_window(&w);
    double col = tb_seconds() / 25.0, x0 = -(double)(COLS / 2 - scope_hoff_shown()) * col;
    if (tb_seconds() >= 99e-9 && w.step >= 1 && w.rate_hz > 0 && !w.roll) {
        col = w.step / w.rate_hz;
        x0 = ((double)w.start - w.trig) / w.rate_hz;
    }
    if (running()) Z.seq++;  // the readout waits for a new capture
    scpi_out_str(out, "#9000000000");
    size_t text0 = out->len;
    scpi_out_int(out, (long)Z.seq);
    scpi_out_str(out, nch == 2 ? ",2\n" : ",1\n");
    for (int i = 0; i < nch; i++) {
        scpi_out_str(out, chs[i] == 2 ? "CHAN2,0,1," : "CHAN1,0,1,");
        scpi_out_int(out, COLS);
        scpi_out_str(out, ",1,");
        scpi_out_sci(out, col, 9);
        scpi_out_str(out, ",");
        scpi_out_sci(out, x0, 9);
        scpi_out_str(out, ",0,");
        scpi_out_sci(out, vdiv_of(&c[i]) * 3.0 / 80.0, 9);
        scpi_out_str(out, ",");
        scpi_out_sci(out, (double)c[i].pos * 16.0 / 15.0, 9);
        scpi_out_str(out, ",128\n");
    }
    if (out->overflow) return SCPI_ERR_TOO_MUCH_DATA;
    uint32_t bytes = (uint32_t)nch * SCOPE_SCREEN_POINTS;
    uint32_t total = (uint32_t)(out->len - text0) + bytes;
    for (int i = 10; i >= 2; i--) {
        out->buf[i] = (char)('0' + total % 10U);
        total /= 10U;
    }
    out->ext = (const uint8_t *)buf;
    out->ext_len = bytes;
    return SCPI_OK;
}

static int q_env(const scpi_req_t *req, scpi_out_t *out) {
    double v = 1500;
    if (req->params[0] && !scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    if (v < 100 || v > 4000 || v != (double)(uint32_t)v) return reply_nan(out, ERR_RANGE);  // 4000 buckets of two samples at most
    return frame_reply(out, 1, 0, (uint32_t)v, true);
}

static int q_meas(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const choices[] = {"SCReen", "RECord", NULL};
    struct rec r;
    int basis = 0;
    if (req->params[0]) {
        basis = scpi_param_choice(req->params, choices);
        if (basis < 0) return SCPI_ERR_ILLEGAL_VALUE;
    }
    if (!ready() || !rec_params(Z.source, &r)) return reply_nan(out, ERR_NO_DATA);
    struct wav_span s = wav_span(basis ? 1 : Z.star, basis ? 0 : Z.stop, 0, r.len);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    int e = lease_take();  // OpenOSC: the leased record, as WAV:SEQ? names it
    if (e) return reply_nan(out, e);
    if (deep_read(Z.source, deep_buffer(), s.end) < 0) return reply_nan(out, ERR_NO_DATA);
    struct wav_meas m;
    wav_measure(deep_buffer(), s.first, s.end, r.rate, r.vdiv, r.pos, &m);
    for (int i = 0; i < 15; i++) {
        if (i) scpi_out_str(out, ",");
        if (m.v[i] != m.v[i]) scpi_out_str(out, "NAN");
        else scpi_out_sci(out, (double)m.v[i], 7);
    }
    scpi_out_str(out, m.clipped ? ",1," : ",0,");
    scpi_out_str(out, m.edge ? "EDGE" : "NONE");
    return SCPI_OK;
}

// --- the table -----------------------------------------------------------------------------------------------

static const scpi_cmd_t cmds[] = {
    {"*ESE", s_ese, q_ese, NULL},
    {"*ESR", NULL, q_esr, NULL},
    {"*STB", NULL, q_stb, NULL},
    {"*SRE", s_none, q_int, (void *)0},
    {"*WAI", s_none, NULL, NULL},
    {":SYSTem:CAPabilities", NULL, q_cap, NULL},
    {":SYSTem:MODE", s_mode, q_mode, NULL},
    {":SYSTem:PARallel", s_off_only, q_int, (void *)0},
    {":SYSTem:REMote", s_off_only, q_int, (void *)0},
    {":SYSTem:VERSion", NULL, q_text, (void *)"1999.0"},
    {":SYSTem:WIRE:RSSI", NULL, q_rssi, NULL},
    {":SYSTem:WIRE:BUZZer:STOP", s_buzz_stop, NULL, NULL},
    {":SYSTem:WIRE:BUZZer", s_buzz, q_buzz, NULL},
    // diagnostics zoyi_gui probes: not here, answered NAN so it hides what depends on them
    {":SYSTem:STALl", NULL, q_nan, NULL},
    {":SYSTem:BOOT", NULL, q_nan, NULL},
    {":SYSTem:PERFormance", NULL, q_nan, NULL},
    {":SYSTem:MEMory", NULL, q_nan, NULL},
    {":SYSTem:CLOCk:MODE", NULL, q_nan, NULL},
    {":WAVeform:SPECtrum", NULL, q_nan, NULL},
    {":BODE:STATe", NULL, q_nan, NULL},
    {":MEASure:FCNT", NULL, q_fcnt, NULL},
    {":MEASure:FCNT:QUALity", NULL, q_fcnt, (void *)1},
    {":CHANnel#:FCNT", NULL, q_fcnt, NULL},

    {"RUN", s_run, NULL, (void *)1},
    {"STOP", s_run, NULL, NULL},
    {"SINGle", s_single, NULL, NULL},
    {"TFORce", s_force, NULL, NULL},
    {":TRIGger:FORCe", s_force, NULL, NULL},
    {"AUToscale", s_auto, NULL, NULL},
    {":TRIGger:STATus", NULL, q_tstat, NULL},
    {":TRIGger:SWEep", s_tswe, q_tswe, NULL},
    {":TRIGger:MODE", s_tmode, q_tmode, NULL},
    {":TRIGger:EDGE:SOURce", s_tsour, q_tsour, NULL},
    {":TRIGger:EDGE:SLOPe", s_tslop, q_tslop, NULL},
    {":TRIGger:EDGE:LEVel", s_tlev, q_tlev, NULL},
    {":TRIGger:EDGE:NREJect", s_nrej, q_int, (void *)0},
    {":TRIGger:POSition", s_tpos, q_tpos, NULL},
    {":TIMebase:SCALe", s_tscal, q_tscal, NULL},
    {":TIMebase:OFFSet", s_toffs, q_toffs, NULL},
    {":CHANnel#:DISPlay", s_disp, q_disp, NULL},
    {":CHANnel#:COUPling", s_coup, q_coup, NULL},
    {":CHANnel#:BWLimit", s_bwl, q_bwl, NULL},
    {":CHANnel#:PROBe", s_prob, q_prob, NULL},
    {":CHANnel#:SCALe", s_scal, q_scal, NULL},
    {":CHANnel#:OFFSet", s_offs, q_offs, NULL},
    {":ACQuire:SRATe", NULL, q_srat, NULL},
    {":ACQuire:MDEPth", s_mdep, q_mdep, NULL},
    {":ACQuire:ROLL", s_roll, q_roll, NULL},
    {":WAVeform:SOURce", s_wsour, q_wsour, NULL},
    {":WAVeform:MODE", s_only, q_text, (void *)"RAW"},
    {":WAVeform:FORMat", s_only, q_text, (void *)"BYTE"},
    {":WAVeform:STARt", s_wpoint, q_wpoint, (void *)0},
    {":WAVeform:STOP", s_wpoint, q_wpoint, (void *)1},
    {":WAVeform:POINts:MODE", s_wmode, q_wmode, NULL},
    {":WAVeform:POINts", s_wpoint, q_wpoint, (void *)2},
    {":WAVeform:SNAPshot", s_snap, NULL, NULL},
    {":WAVeform:SEQuence", NULL, q_seq, NULL},
    {":WAVeform:PREamble", NULL, q_pre, NULL},
    {":WAVeform:DATA", NULL, q_data, NULL},
    {":WAVeform:FRAMe", NULL, q_fram, NULL},
    {":WAVeform:VIEW", NULL, q_view, NULL},
    {":WAVeform:ENVelope", NULL, q_env, NULL},
    {":WAVeform:MEASure", NULL, q_meas, NULL},
};

void zoyi_scpi_register(const char *version, volatile uint32_t *inject_key) {
    memset(&Z, 0, sizeof Z);
    Z.source = 1;
    Z.version = version;
    Z.inject_key = inject_key;
    memset(&F, 0, sizeof F);
    memset(&L, 0, sizeof L);
    SCPI_REGISTER(cmds);
    scpi_before_set(before_set);
}

void zoyi_scpi_poll(uint32_t now) {
    if (!L.on) return;
    if (now - L.at >= (F.active ? LEASE_FRAME_MS : LEASE_IDLE_MS) || modes_current() != MODE_SCOPE) lease_drop();
}
