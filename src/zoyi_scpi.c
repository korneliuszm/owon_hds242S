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
#include "sertrig.h"
#include "timebase.h"
#include "vdiv.h"
#include "trigout.h"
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
    uint8_t pmode;  // WAV:POIN:MODE, a WAV_* of wav_calc.h
    uint32_t seq;
    uint8_t ese;
    const char *version;
    volatile uint32_t *inject_key;
} Z = {.source = 1, .version = "0"};

static bool is_ch(int c) { return c == 1 || c == 2; }
static int chan(const scpi_req_t *req) { return req->nsuffix && is_ch(req->suffix[0]) ? req->suffix[0] : 0; }

static bool grouped;  // a field of ACQ:STAT? or ACQ:SETT? is being answered

// A query that has no answer: NAN and the error that says why, as OpenOSC (in a grouped reply NAN alone)
static int reply_nan(scpi_out_t *out, int err) {
    scpi_out_str(out, "NAN");
    if (!grouped) scpi_error_push(err);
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

// OpenOSC's capability line (its docs/SCPI_DESKTOP.md): 2 inputs, the longest record (8000; our gateware's 65536),
// interleave by timebase, no parallel
// screens, no OpenOSC upload or install; GEN and DMM left out (neither value fits). zoyi_gui shows panels by DATA and CAL.
// FW is our version; OPENOSC= (ours) the OpenOSC command level we answer (scpi.h).
static int q_cap(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "MODEL=HDS25S,FW=");
    scpi_out_str(out, Z.version);
    scpi_out_str(out, ",OPENOSC=" OPENOSC_LEVEL ",CHAN=2,REC=");
    scpi_out_int(out, (long)scope_depth_max());
    scpi_out_str(out, ",INTL=AUTO,PAR=0,UPL=0,INST=0,DATA=WAVE;ENV;VIEW;MEAS;DEC;CONT;MENU;FILES;CLOCK;VWARN;RSSI;REF;PROF");
    scpi_out_str(out, scope_can_segments() ? ";SEGM,CAL=ZERO" : ",CAL=ZERO");
    return SCPI_OK;
}

// OpenOSC's `wifi,ble,apClients` in dBm. No Wi-Fi; the BLE level comes from the bridge, which appends it to a host's line
// (bridge/main/rssitag.h); without it (USB, an older bridge, no level) NAN, as OpenOSC with its module unavailable.
// Any other parameter is -108, as OpenOSC gives for a query that takes none; still one reply line (replywait.h)
static int q_rssi(const scpi_req_t *req, scpi_out_t *out) {
    long dbm;
    bool ble = req->params[0];
    if (ble && (!scpi_param_long(req->params, &dbm) || dbm > 0 || dbm < -127))
        return reply_nan(out, SCPI_ERR_PARAM_NOT_ALLOWED);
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

// OpenOSC's SYST:PROF? (its GitHub #551, OpenOSC 1a82c269): the command profile the unprefixed
// commands follow, DS1052 (scope) or XDM1041 (meter). OpenOSC keeps it apart from *IDN?; ours is always FreeHDS's. It
// follows the screen, as OpenOSC's follows the measurement: the meter's commands answer on the meter screen only. A
// parameter is -108, as OpenOSC gives for a query that takes none
SLOW static int q_prof(const scpi_req_t *req, scpi_out_t *out) {
    if (req->params[0]) return reply_nan(out, SCPI_ERR_PARAM_NOT_ALLOWED);
    scpi_out_str(out, modes_current() == MODE_METER ? "XDM1041" : "DS1052");
    return SCPI_OK;
}

SLOW static int s_prof(const scpi_req_t *req) {
    (void)req;
    return SCPI_ERR_PARAM_NOT_ALLOWED;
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
    if (scope_vernier()) {  // Timebase > Fine: the value itself, to 3 digits within 5 ns-10 s
        double ns = v * 1e9 + 0.5;
        return scope_set_timebase(timebase_of_ns(ns >= 2e10 ? TIMEBASE_NS_MAX : (uint64_t)ns)) ? SCPI_OK : ERR_STATE;
    }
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

// Volts a division at the probe tip: 25 rows of the screen, and 25 counts of samples taken at RANGE (the same but at a
// fine V/div)
static double tip_volts(const struct scope_channel *c, uint32_t uv) { return (double)uv * c->probe / 1e6; }
static double vdiv_of(const struct scope_channel *c) { return tip_volts(c, c->uv); }
static double counts_vdiv(const struct scope_channel *c, unsigned range) { return tip_volts(c, vdiv_step_uv(range)); }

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
    double bnc = v * 1e6 / c.probe + 0.5;
    uint32_t uv = vdiv_round(bnc >= VDIV_UV_MAX ? VDIV_UV_MAX : (uint32_t)bnc);  // Channel > Fine: to 3 digits within the limits
    if (!scope_vdiv_vernier(ch)) uv = vdiv_step_uv(vdiv_nearest(uv));
    return scope_set_vdiv_uv(ch, uv) ? SCPI_OK : ERR_STATE;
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
    return scope_set_pos(ch, (int)n) ? SCPI_OK : ERR_STATE;  // stopped, stock's record can't move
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

// OpenOSC's probe type (c7c0159a): VOLTage only, the scope has no current probe (AMPere -241)
static int q_unit(const scpi_req_t *req, scpi_out_t *out) {
    if (!chan(req)) return SCPI_ERR_ILLEGAL_VALUE;
    scpi_out_str(out, "VOLT");
    return SCPI_OK;
}

SLOW static int s_unit(const scpi_req_t *req) {
    static const char *const units[] = {"VOLTage", "AMPere", NULL};
    if (!chan(req)) return SCPI_ERR_ILLEGAL_VALUE;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    int u = scpi_param_choice(req->params, units);
    if (u < 0) return SCPI_ERR_ILLEGAL_VALUE;
    return u ? ERR_HARDWARE : SCPI_OK;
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
    scpi_out_str(out, t.gen ? "WGEN" : t.source == 2 ? "CHAN2" : "CHAN1");
    return SCPI_OK;
}

SLOW static int s_tsour(const scpi_req_t *req) {
    static const char *const choices[] = {"CHAN1", "CHAN2", "WGEN", NULL};  // WGEN: Keysight's
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (c == 2) {
        enum trigout_err e = trigout_source_gen();
        return e == TRIGOUT_OK ? SCPI_OK : e == TRIGOUT_NONE ? ERR_HARDWARE : ERR_STATE;
    }
    return scope_set_source(c + 1) ? SCPI_OK : ERR_STATE;  // CH2 needs CH2 on
}

static int q_tslop(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, t.edge == SCOPE_EDGE_EITHER ? "EITH" : t.edge == SCOPE_EDGE_FALL ? "NEG" : "POS");
    return SCPI_OK;
}

// OpenOSC's trigger types (EDGE, PULSe, RUNT, SLOPe) and ours where it has none (Rigol's WINDow, TIMeout, NEDGe; UART,
// I2C: sertrig.c), in enum scope_trig_kind's order; VIDeo is none here. Stock's gateware: EDGE only, the others -241
static const char *const tmode_words[] = {"EDGE",    "PULSe", "RUNT",  "WINDow", "SLOPe",
                                          "TIMeout", "NEDGe", "UART",  "I2C",    "VIDeo", NULL};
static const char *const tmode_replies[] = {"EDGE", "PULS", "RUNT", "WIND", "SLOP", "TIM", "NEDG", "UART", "I2C"};
_Static_assert(sizeof tmode_replies / sizeof tmode_replies[0] == SCOPE_TK_COUNT, "a reply per kind");

SLOW static int q_tmode(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, tmode_replies[t.kind]);
    return SCPI_OK;
}

SLOW static int s_tmode(const scpi_req_t *req) {
    int c = scpi_param_choice(req->params, tmode_words);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (c == (int)SCOPE_TK_SERIAL || c == (int)SCOPE_TK_I2C) sertrig_poll();  // a DEC:* of this line counts
    if (c == (int)SCOPE_TK_I2C && scope_can_i2c()) return scope_pick_i2c() ? SCPI_OK : ERR_STATE;
    return c < (int)SCOPE_TK_COUNT && scope_set_trig_kind((enum scope_trig_kind)c) ? SCPI_OK : ERR_HARDWARE;
}

// OpenOSC's time condition, strict: GREater (t > lower), LESS (t < upper), INSide, OUTSide, ANY (scope_when's order)
static const char *const when_words[] = {"GREater", "LESS", "INSide", "OUTSide", "ANY", NULL};
static const char *const when_replies[] = {"GRE", "LESS", "INS", "OUTS", "ANY"};
_Static_assert(sizeof when_replies / sizeof when_replies[0] == SCOPE_WHENS, "a reply per condition");

SLOW static int q_twhen(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, when_replies[t.when]);
    return SCPI_OK;
}

SLOW static int s_twhen(const scpi_req_t *req) {
    int c = scpi_param_choice(req->params, when_words);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    struct scope_trigger t;
    scope_trigger(&t);
    // Our runt has no width condition (provisional, 2026-12-19: chosen for the owner, to confirm): RUNT ignores the
    // condition, so RUNT is always taken and only a condition other than ANY while it is set is a settings conflict
    if (t.kind == SCOPE_TK_RUNT && c != SCOPE_WHEN_ANY && scope_can_trig_kinds()) return ERR_STATE;
    return scope_set_trig_when((enum scope_when)c) ? SCPI_OK : ERR_HARDWARE;
}

// A time argument in whole ns, from lo; -1 off the range (OpenOSC's limits: 1 ns to 1 s)
SLOW static long time_ns(const scpi_req_t *req, long lo, int *err) {
    double v;
    *err = SCPI_OK;
    if (!oscfmt_parse(req->params, "s", &v)) *err = SCPI_ERR_DATA_TYPE;
    else if (!(v * 1e9 >= lo - 0.5 && v * 1e9 < SCOPE_TRIG_NS_MAX + 0.5)) *err = ERR_RANGE;
    return *err ? -1 : (long)oscfmt_round(v * 1e9);
}

// TRIG:TIME:LOWer and :UPPer (ctx 1): pulse width's and slope's limits; Timeout's time and the Nth edge's idle time
// are the lower one
SLOW static int q_ttime(const scpi_req_t *req, scpi_out_t *out) {
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_sci(out, (double)(req->ctx ? t.up_ns : t.low_ns) * 1e-9, 9);  // 10 digits: 1 ns in 1 s
    return SCPI_OK;
}

SLOW static int s_ttime(const scpi_req_t *req) {
    int err;
    long ns = time_ns(req, SCOPE_TRIG_NS_MIN, &err);
    if (err) return err;
    return scope_set_trig_time(req->ctx != NULL, (uint32_t)ns) ? SCPI_OK : ERR_HARDWARE;
}

// OpenOSC's :TRIGger:HOLDoff (bfae637a; ours first, under Rigol's name): 0 (off) to 1 s, in the trigger's samples, where
// OpenOSC takes 100 us to 10 s; stock's gateware takes only 0
SLOW static int q_thold(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_sci(out, (double)t.hold_ns * 1e-9, 9);
    return SCPI_OK;
}

SLOW static int s_thold(const scpi_req_t *req) {
    int err;
    long ns = time_ns(req, 0, &err);
    if (err) return err;
    return scope_set_holdoff((uint32_t)ns) ? SCPI_OK : ERR_HARDWARE;
}

// Rigol's :TRIGger:NEDGe:EDGE: the Nth edge's N, 1-65535
SLOW static int q_tnth(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_int(out, t.nth);
    return SCPI_OK;
}

SLOW static int s_tnth(const scpi_req_t *req) {
    long n;
    if (!scpi_param_long(req->params, &n)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    if (n < 1 || n > (long)SCOPE_TRIG_NTH_MAX) return ERR_RANGE;
    return scope_set_nth((unsigned)n) ? SCPI_OK : ERR_HARDWARE;
}

// OpenOSC's TRIG:LEV:LOW and :HIGH (ctx 1): the band's ends, of the two levels the lower and the higher; the first
// level is the one TRIG:EDGE:LEV and the keys move. A low above the other end, or a high below it, is -222, judged in
// whole counts as the level is kept (OpenOSC compares the rounded code).
SLOW static int q_tband(const scpi_req_t *req, scpi_out_t *out) {
    struct scope_trigger t;
    scope_trigger(&t);
    bool high = req->ctx != NULL, first = high == (t.level_uv >= t.level2_uv);
    scpi_out_sci(out, (double)(first ? t.level_uv : t.level2_uv) * 1e-6, 6);
    return SCPI_OK;
}

SLOW static int s_tband(const scpi_req_t *req) {
    double v;
    if (!oscfmt_parse(req->params, "V", &v)) return SCPI_ERR_DATA_TYPE;
    double uv = v * 1e6;
    if (!(uv >= -5e10 && uv <= 5e10)) return ERR_RANGE;
    if (!scope_can_trig_kinds()) return ERR_HARDWARE;
    struct scope_trigger t;
    scope_trigger(&t);
    bool high = req->ctx != NULL, first = high == (t.level_uv >= t.level2_uv);
    int64_t other = first ? t.level2_uv : t.level_uv, n = (int64_t)(uv < 0 ? uv - 0.5 : uv + 0.5);
    int64_t kept = scope_trig_level_round(n);
    if (high ? kept < other : kept > other) return ERR_RANGE;
    if (first) scope_set_trigger_uv(n);
    else scope_set_trigger2_uv(n);
    return SCPI_OK;
}

// OpenOSC's two and Keysight's EITHer, which OpenOSC has not; enum scope_edge's order
SLOW static int s_tslop(const scpi_req_t *req) {
    static const char *const choices[] = {"POSitive", "NEGative", "EITHer", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (scope_set_edge((enum scope_edge)c)) return SCPI_OK;
    return scope_can_trig_kinds() ? ERR_STATE : ERR_HARDWARE;  // Either: not this type's, not stock's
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
    scope_choose_sweep((enum scope_sweep)c);  // as OpenOSC: held, its record stays until RUN (SING arms)
    return SCPI_OK;
}

// OpenOSC's noise reject (Keysight's :TRIGger:NREJect): of every type; stock's gateware has none
SLOW static int q_nrej(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_int(out, t.nrej);
    return SCPI_OK;
}

SLOW static int s_nrej(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    return scope_set_noise_reject(on) ? SCPI_OK : ERR_HARDWARE;
}

// --- acquisition telemetry -----------------------------------------------------------------------------------

static int q_srat(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_window w;
    scope_window(&w);
    scpi_out_sci(out, w.rate_hz, 6);
    return SCPI_OK;
}

// The length of the record a read gets, WAV:PRE?'s points: stopped, the shown one's; else the next capture's. The panel
// reads both channels in one block only where the two agree (docs/panel.md)
static int q_mdep(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, (long)scope_depth_format());
    return SCPI_OK;
}

// OpenOSC's: the shortest length that gives each channel at least v values; more than the format holds -222. What ?
// just said changes nothing, and what a running record holds is the whole memory again. Stock's: its 8000 only.
SLOW static int s_mdep(const scpi_req_t *req) {
    long v;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (!scope_can_depth()) return v == (long)scope_depth_format() ? SCPI_OK : ERR_RANGE;  // the stock bitstream's 8000
    uint32_t told = scope_depth_format();
    uint32_t most = scope_depth_whole(false);  // one channel 65536, two 32768, high resolution 8000
    // A host giving back what it read, unless that asks for the whole memory, which a shorter length set may equal
    if (v == (long)told && scope_depth() >= told && (told < scope_depth_whole(true) || told > most)) return SCPI_OK;
    if (v < 1 || (unsigned long)v > most) return ERR_RANGE;
    unsigned i = 0;
    while (i < SCOPE_DEPTHS - 1U && scope_depth_value(i) < (unsigned long)v) i++;
    scope_set_depth(scope_depth_value(i) < scope_depth_whole(true) ? scope_depth_value(i) : scope_depth_max());
    return SCPI_OK;
}

// OpenOSC's ACQ:INT? and ACQ:INT:STAT?: no choice here, CH1 alone interleaves by the timebase. The state is of the
// settings: 1 or 0, then why not in OpenOSC's blocker bits (docs/scpi.md)
enum { INT_TIMEBASE = 4, INT_CHANNELS = 8, INT_ROLLING = 16 };

static int q_interleave(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "AUTO");
    return SCPI_OK;
}

SLOW static int q_interleave_state(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_channel c2;
    scope_channel(2, &c2);
    bool active = scope_trig_step_ns() == 4U;  // the trigger's samples: 4 ns only at 250 MS/s
    int why = active ? 0 : c2.on ? INT_CHANNELS : INT_TIMEBASE;
    if (!active && scope_hoff_rolling()) why |= INT_ROLLING | INT_TIMEBASE;
    scpi_out_str(out, active ? "1," : "0,");
    scpi_out_int(out, why);
    return SCPI_OK;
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
    uint32_t most = scope_depth_max();  // the backend's longest record: stock's 8000
    if (which < 2) {
        if (n < 1 || n > most) return ERR_RANGE;
        if (which == 0) Z.star = n;
        else Z.stop = n;
    } else {
        if ((n && n < 100) || n > most) return ERR_RANGE;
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
    static const char *const choices[] = {"STRide", "PEAK", "MEAN", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    Z.pmode = (uint8_t)c;
    return SCPI_OK;
}

static int q_wmode(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const names[] = {"STR", "PEAK", "MEAN"};
    (void)req;
    scpi_out_str(out, names[Z.pmode]);
    return SCPI_OK;
}

static bool running(void) {  // from RUN on: the state follows at the scope's next poll
    struct scope_info si;
    scope_info(&si);
    return si.running;
}

// --- the record lease (OpenOSC's scpi/engine.cpp frame(), waveform.cpp; docs/scpi.md "One record") ------------------
// The first read takes the newest record; PRE?, DATA?, SEQ?, MEAS? of either channel then read that one, until WAV:SNAP,
// PRE? again on a channel, FRAM?/ENV?/VIEW?, a set command, a key or LEASE_IDLE_MS without a read. Running, the
// acquisition is paused meanwhile (scope_pause), as OpenOSC's lease holds its capture. WAV:SEQ? numbers the records.
// A key while a reply's later pieces are still to be read lets go after the last (ending): what restarts the capture
// before then ends the pause itself (scope.c), and the pieces left go out as mid-scale with -230 (lease_same).
#define LEASE_IDLE_MS 2000U  // OpenOSC's is 10 s; the scope's own trace stands still while one is held
#define LEASE_FRAME_MS 10000U  // while a block is owed (a frame's second channel, a piece): a stalled host ends it too
#define LEASE_WAIT_MS 1000U  // the longest a read waits for a record newer than the last restart, as OpenOSC's

static struct {
    bool on, held;   // a record is leased; the acquisition paused for it (else the scope is stopped)
    bool ending;     // let go once the reply going out has read it
    uint8_t pre;     // the channels whose PRE? answered under this lease (bit ch - 1)
    uint32_t at;     // the last read of it
    uint32_t stops;  // scope_info.stops of the stopped record last leased
    int32_t shift;   // samples WAV:FRAM?'s window of it lies past START (follow)
    uint32_t setup, kept;  // scope_info.setup_ms as it was taken, and .stops with it as the stopped record
} L;

static void lease_drop(void) {
    if (L.on && L.held && modes_current() == MODE_SCOPE) deep_resume(true);  // off the scope screen: scope_resume's
    L.on = L.held = L.ending = false;
    L.pre = 0;
    L.shift = 0;
}

// Whether channel ch of the leased record can still be read: not after a restart, another Stop or segment, CH2 off
SLOW static bool lease_same(int ch) {
    struct scope_info si;
    struct scope_channel c;
    scope_info(&si);
    scope_channel(ch, &c);
    if (!L.on || !c.on || modes_current() != MODE_SCOPE || si.setup_ms != L.setup) return false;
    return (L.held && scope_paused()) || (!si.running && si.stops == L.kept);
}

// The leased record, or the newest: 0, or the error the read answers NAN with. Running, the record must have begun
// after the last restart (a full setup: a setting, a Run, the end of a lease), waited for here up to LEASE_WAIT_MS;
// a key pressed meanwhile ends the wait, so the main loop sees it.
static int lease_take(void) {
    if (L.ending) lease_drop();  // its reply was dropped on the way
    if (L.on && (L.held ? scope_paused() : !running())) {  // else Run, Stop or a sweep change ended it meanwhile
        L.at = board_millis();
        return 0;
    }
    L.on = L.held = false;
    L.pre = 0;
    L.shift = 0;
    if (modes_current() != MODE_SCOPE) return ERR_NO_DATA;
    if (!res_acq_may_hold()) return ERR_STATE;
    struct scope_info si;
    scope_info(&si);
    if (si.running) {
        if (si.stopping) return ERR_NO_DATA;  // no pause until the Stop's capture ends: nothing to wait for here
        uint32_t t0 = board_millis(), need = scope_fresh_ms(), gone = t0 - si.setup_ms;
        if (gone < need && need - gone > LEASE_WAIT_MS) return ERR_NO_DATA;
        // Then a capture under way that wrote over the shown record (ours, past half its ring): a pause would keep
        // none, so it is waited for within the same LEASE_WAIT_MS, or no data (Normal without a trigger)
        for (;;) {
            uint32_t now = board_millis(), spent = now - t0, busy = 0;
            if (now - si.setup_ms >= need && (busy = scope_busy_ms()) == 0) break;
            if (busy && (spent >= LEASE_WAIT_MS || busy > LEASE_WAIT_MS - spent)) return ERR_NO_DATA;
            if (keys_code() != KEYS_IDLE) return ERR_NO_DATA;
            board_watchdog_feed();
            uart_link_poll();  // the bridge's bytes into the line queue: its ring holds 14 ms
            scope_relay_poll();  // a range change's relay pulse ends on time
        }
        if (!deep_hold()) return ERR_NO_DATA;
        if (!scope_has_record()) {  // none yet (Normal without a trigger): the scope runs on, nothing held
            deep_resume(true);
            return ERR_NO_DATA;
        }
        L.held = true;
        Z.seq++;
    } else if (si.stops != L.stops) {  // another stopped record: a Stop, a finished Single
        L.stops = si.stops;
        Z.seq++;
    }
    L.on = true;
    L.setup = si.setup_ms;
    L.kept = si.stops + L.held;  // the Run/Stop key's Stop keeps the held one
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
    double at;  // the trigger's sample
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
    r->at = w.roll ? 0 : w.trig;  // at the offset the record was taken with
    if (r->at - (double)(int32_t)r->at == 0.5) r->at += 1.0 / 512;  // ours counts 1/256: never a tie for a host to round
    r->xorig = -r->at * r->xinc;
    double vdiv = counts_vdiv(&c, c.rec_range);  // the record's counts: its range's, not the V/div shown
    r->vdiv = (float)vdiv;
    r->pos = c.rec_pos;
    r->yinc = vdiv * 3.0 / 80.0;
    r->yorg = (double)c.rec_pos * 16.0 / 15.0;
    r->roll = w.roll;
    return true;
}

// "0,<type>,<points>,1,<xinc>,<xorig>,0,<yinc>,<yorg>,128", the window's own when WIN
static void put_pre(scpi_out_t *out, const struct rec *r, int mode, uint32_t points, uint32_t stride, uint32_t first) {
    scpi_out_str(out, "0,");
    scpi_out_int(out, mode);
    scpi_out_str(out, ",");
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

// WAV:STOP in a record of len values: their lengths change with Single, channels and mode (ours), so one set for a
// longer record is cut to this one's end
static uint32_t stop_in(uint32_t len) { return Z.stop > len ? len : Z.stop; }

// Ours triggers up to 2 samples apart from record to record, and a panel cuts its window by the sample it was TOLD: a
// frame's START follows (docs/scpi.md). R's trigger past the one told; 0, and told anew, past FOLLOW_MAX.
#define FOLLOW_MAX 3
static int32_t told;

static int32_t follow(const struct rec *r) {
    int32_t t = (int32_t)(r->at + 0.5), d = t - told;
    if (d >= -FOLLOW_MAX && d <= FOLLOW_MAX) return d;
    told = t;
    return 0;
}

// WAV:STAR..STOP of the leased record, followed as far as the record reaches
static struct wav_span window_of(const struct rec *r) {
    struct wav_span s = wav_span(Z.star, stop_in(r->len), Z.poin, r->len);
    int32_t first = (int32_t)s.first + L.shift, end = (int32_t)s.end + L.shift;
    if (s.range && first >= 0 && end <= (int32_t)r->len) s.first = (uint32_t)first, s.end = (uint32_t)end;
    return s;
}

static int q_pre(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct rec r;
    uint8_t bit = (uint8_t)(1U << (Z.source - 1));
    if (L.on && (L.pre & bit)) lease_drop();  // OpenOSC: PRE? again on a channel takes a newer record
    int e = lease_take();
    if (e) return reply_nan(out, e);
    if (!rec_params(Z.source, &r)) return reply_nan(out, ERR_NO_DATA);
    L.pre |= bit;
    told = (int32_t)(r.at + 0.5);
    L.shift = 0;
    if (!Z.poin) {  // the whole record, whatever the window
        put_pre(out, &r, WAV_STR, r.len, 1, 0);
        return SCPI_OK;
    }
    struct wav_span s = window_of(&r);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    put_pre(out, &r, wav_mode(Z.pmode, s.stride), s.sent, s.stride, s.first);
    return SCPI_OK;
}

// A window past the record buffer (our gateware's records, to 65536 values) goes out in pieces: each piece's values
// read from the FPGA behind the last, under the lease, and reduced in place. One channel after the other (WAV:FRAM?).
static struct stream {
    bool active, failed;  // active: pieces still to read; failed: one went out as mid-scale (-230 queued once)
    uint8_t mode;      // WAV_*, for every piece
    uint8_t nch, i;    // channels to send, the one being sent
    int chs[2];
    struct wav_span s;  // over the whole record
    uint32_t k;         // chs[i]'s next point
} S;

// chs[i]'s next points into b (room bytes, at most a record buffer's values); active ends with the last. A read that fails,
// or a record gone meanwhile, sends mid-scale for them, so the block keeps the length its header gave: *ok false.
static size_t piece(uint8_t *b, size_t room, bool *ok) {
    *ok = true;
    if (S.k >= S.s.sent) {
        S.i++;
        S.k = 0;
    }
    uint32_t pts = (uint32_t)(room / S.s.stride), left = S.s.sent - S.k;
    pts = pts < left ? pts : left;
    uint32_t a = S.s.first + S.k * S.s.stride, e = a + pts * S.s.stride;
    e = e < S.s.end ? e : S.s.end;
    struct wav_span sub = {0, e - a, S.s.stride, pts, true};
    size_t bytes = pts << S.mode;
    *ok = lease_same(S.chs[S.i]) && deep_read_at(S.chs[S.i], (int8_t *)b, a, e - a) == (int)(e - a);
    if (!*ok) wav_blank(b, bytes, S.mode);
    else wav_extract((const int8_t *)b, b, &sub, S.mode);
    S.k += pts;
    S.active = S.i + 1 < S.nch || S.k < S.s.sent;
    return bytes;
}

// The buffer's bytes behind rest_n unsent ones; after a key to the meter only those below its trend, already in there
static size_t buf_room(size_t rest_n) {
    return (modes_current() == MODE_SCOPE ? DEEP_BUF_LEN : DEEP_REPLY_CAP) - rest_n;
}

static size_t stream_more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    uint8_t *b = (uint8_t *)deep_buffer();
    if (!next || !S.active) {  // dropped, or already done
        S.active = false;
        if (L.ending) lease_drop();
        return rest_n;
    }
    L.at = board_millis();
    if (rest_n) memmove(b, rest, rest_n);
    bool ok;
    size_t room = buf_room(rest_n), n = piece(b + rest_n, room < DEEP_LEN ? room : DEEP_LEN, &ok);
    if (!ok && !S.failed) scpi_error_push(ERR_NO_DATA);  // the block's length stands: the error tells the host
    S.failed |= !ok;
    if (L.ending && !S.active) lease_drop();  // all read: the key's scope runs on
    *next = b;
    return rest_n + n;
}

// The block's header for n bytes still to come: "#<digits><n>"
static void block_head(scpi_out_t *out, uint32_t n) {
    char d = '1';
    for (uint32_t t = n; t >= 10U; t /= 10U) d++;
    scpi_out_str(out, "#");
    scpi_out_bytes(out, &d, 1);
    scpi_out_int(out, (long)n);
}

// The first piece, read before any header is written: false if it failed, which the query answers NAN as for no record
static bool stream_begin(const int *chs, int nch, const struct wav_span *s, int mode, size_t *n) {
    S = (struct stream){.active = true, .mode = (uint8_t)mode, .nch = (uint8_t)nch, .s = *s};
    S.chs[0] = chs[0];
    S.chs[1] = nch > 1 ? chs[1] : 0;
    bool ok;
    *n = piece((uint8_t *)deep_buffer(), DEEP_LEN, &ok);
    S.active &= ok;
    return ok;
}

static int stream_reply(scpi_out_t *out, size_t n) {
    if (out->overflow) {
        S.active = false;
        return SCPI_ERR_TOO_MUCH_DATA;
    }
    out->ext = (const uint8_t *)deep_buffer();
    out->ext_len = n;
    out->more = stream_more;
    return SCPI_OK;
}

// The lease first, as PRE?'s: the record it takes (after a setting, a newer one) is the one described and sent
static int q_data(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct rec r;
    if (!ready()) return reply_nan(out, ERR_NO_DATA);
    int e = lease_take();
    if (e) return reply_nan(out, e);
    if (!rec_params(Z.source, &r)) return reply_nan(out, ERR_NO_DATA);
    struct wav_span s = window_of(&r);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    int mode = wav_mode(Z.pmode, s.stride);  // STR for the whole record: its stride is 1
    if (s.end > DEEP_LEN) {  // our gateware's longer records: in pieces
        int ch[1] = {Z.source};
        size_t n;
        if (!stream_begin(ch, 1, &s, mode, &n)) return reply_nan(out, ERR_NO_DATA);
        block_head(out, s.sent << mode);
        return stream_reply(out, n);
    }
    if (deep_read(Z.source, deep_buffer(), s.end) < 0) return reply_nan(out, ERR_NO_DATA);
    uint32_t bytes = wav_extract(deep_buffer(), (uint8_t *)deep_buffer(), &s, mode);
    scpi_out_block(out, deep_buffer(), bytes);
    return SCPI_OK;
}

// WAV:FRAM? and WAV:ENV?: "seq,channels\n", a preamble line a channel, then each channel's bytes in one block (#9, LF at its
// end). One record buffer: the first channel goes out while the second is read behind it (usb.c stream_refill), from
// the same record: the lease keeps it
static struct {
    bool active, lost;  // lost: its record is gone, mid-scale goes out for it (-230 queued)
    uint8_t mode;
    int ch;  // the second channel
    struct wav_span s;
    uint32_t bytes;  // still to come
} F;

_Static_assert(DEEP_BUF_LEN - DEEP_LEN >= UART_REFILL_AT, "USART0's unsent rest and a whole record fit the record buffer");

static size_t frame_more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    uint8_t *b = (uint8_t *)deep_buffer();
    if (!next || !F.active) {  // dropped, or already done
        F.active = false;
        if (L.ending) lease_drop();
        return rest_n;
    }
    L.at = board_millis();
    if (rest_n) memmove(b, rest, rest_n);
    size_t room = buf_room(rest_n), n = F.bytes;
    bool ok = !F.lost && room >= F.s.end && lease_same(F.ch) && deep_read(F.ch, (int8_t *)b + rest_n, F.s.end) == (int)F.s.end;
    if (L.ending) lease_drop();  // all read: the key's scope runs on
    if (ok) {
        wav_extract((int8_t *)b + rest_n, b + rest_n, &F.s, F.mode);
    } else {  // the record was lost: mid-scale stands in, and -230 once
        if (!F.lost) scpi_error_push(ERR_NO_DATA);
        F.lost = true;
        n = n < room ? n : room & ~(size_t)3;  // whole points of any mode
        wav_blank(b + rest_n, n, F.mode);
    }
    F.bytes -= n;
    F.active = F.bytes != 0;
    *next = b;
    return rest_n + n;
}

// The nine digits of the reply's "#9000000000", once its length is known
static void block_len(scpi_out_t *out, uint32_t total) {
    for (int i = 10; i >= 2; i--) {
        out->buf[i] = (char)('0' + total % 10U);
        total /= 10U;
    }
}

static int frame_reply(scpi_out_t *out, uint32_t points, bool peak_forced) {  // peak_forced: the whole record, as pairs
    struct rec r[2];
    int chs[2], nch = 0;
    if (!ready()) return reply_nan(out, ERR_NO_DATA);
    lease_drop();  // OpenOSC: each frame is a newer record (the same one while stopped); described once it is taken
    int e = lease_take();
    if (e) return reply_nan(out, e);
    for (int ch = 1; ch <= 2; ch++) {
        if (rec_params(ch, &r[nch])) chs[nch++] = ch;
    }
    if (nch == 0) return reply_nan(out, ERR_NO_DATA);
    L.shift = peak_forced ? 0 : follow(&r[0]);
    struct wav_span s = peak_forced ? wav_span(1, 0, points, r[0].len) : window_of(&r[0]);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    int mode = wav_mode(peak_forced ? WAV_PEAK : points ? Z.pmode : WAV_STR, s.stride);
    uint32_t bytes = s.sent << mode;
    if (peak_forced && s.stride < 2) return reply_nan(out, ERR_RANGE);
    bool pieces = s.end > DEEP_LEN;  // our gateware's longer records
    size_t first = 0;
    if (pieces ? !stream_begin(chs, nch, &s, mode, &first) : deep_read(chs[0], deep_buffer(), s.end) < 0)
        return reply_nan(out, ERR_NO_DATA);
    // the header: "#9" and nine digits for the length, patched when the lines are in
    scpi_out_str(out, "#9000000000");
    size_t text0 = out->len;
    scpi_out_int(out, (long)Z.seq);
    scpi_out_str(out, nch == 2 ? ",2\n" : ",1\n");
    for (int i = 0; i < nch; i++) {
        scpi_out_str(out, chs[i] == 2 ? "CHAN2," : "CHAN1,");
        put_pre(out, &r[i], mode, s.sent, s.stride, s.first);
        scpi_out_str(out, "\n");
    }
    if (out->overflow) return stream_reply(out, 0);  // too much data; a stream begun ends
    block_len(out, (uint32_t)(out->len - text0) + bytes * (uint32_t)nch);
    if (pieces) return stream_reply(out, first);
    wav_extract(deep_buffer(), (uint8_t *)deep_buffer(), &s, mode);
    out->ext = (const uint8_t *)deep_buffer();
    out->ext_len = bytes;
    if (nch == 2) {
        F.active = true;
        F.lost = false;
        F.ch = chs[1];
        F.s = s;
        F.mode = (uint8_t)mode;
        F.bytes = bytes;
        out->more = frame_more;
    }
    return SCPI_OK;
}

static int q_fram(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    return frame_reply(out, Z.poin, false);
}

// WAV:VIEW?'s and WAV:ENV?'s argument: 100 to MOST buckets, DEF without one
static int buckets(const scpi_req_t *req, uint32_t def, uint32_t most, uint32_t *n) {
    double v = def;
    if (req->params[0] && !scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    if (v < 100 || v > most || v != (double)(uint32_t)v) return ERR_RANGE;
    *n = (uint32_t)v;
    return SCPI_OK;
}

// WAV:VIEW?: the screen's 300 columns as WAV:STAR..STOP's buckets, or past the screen themselves (docs/scpi.md), without the
// stop a record read needs, which blanks the trace for a moment (a panel at 20 reads/s left it blank, 2026-12-03).
static int q_view(const scpi_req_t *req, scpi_out_t *out) {
    enum { COLS = SCOPE_SCREEN_POINTS / 2, MOST = 1024 };
    _Static_assert(4 * MOST + 2 * SCOPE_SCREEN_POINTS <= DEEP_BUF_LEN, "two channels' buckets end before the columns");
    uint32_t n;
    int e = buckets(req, 320, MOST, &n);
    if (e) return e == ERR_RANGE ? reply_nan(out, e) : e;
    if (!ready()) return reply_nan(out, ERR_NO_DATA);
    struct scope_channel c[2];
    int chs[2], nch = 0;
    for (int ch = 1; ch <= 2; ch++) {
        scope_channel(ch, &c[nch]);
        if (scope_can_zoom()) c[nch].range = c[nch].rec_range, c[nch].pos = c[nch].rec_pos;  // the points are as sampled
        if (c[nch].on) chs[nch++] = ch;
    }
    if (nch == 0) return reply_nan(out, ERR_NO_DATA);
    lease_drop();  // OpenOSC's preview lets its record go: so does ours, and the screen runs on
    uint8_t *buf = (uint8_t *)deep_buffer(), *cols = buf + DEEP_BUF_LEN - 2 * SCOPE_SCREEN_POINTS;
    for (int i = 0; i < nch; i++) {
        int8_t *v = (int8_t *)cols + i * SCOPE_SCREEN_POINTS;
        if (scope_read_screen(chs[i], v, SCOPE_SCREEN_POINTS) < 0) return reply_nan(out, ERR_NO_DATA);
        for (unsigned k = 0; k < COLS; k++) {  // (max, min) counts to (min, max) bytes, as a record's
            int8_t hi = v[2 * k], lo = v[2 * k + 1];
            uint8_t *b = (uint8_t *)v + 2 * k;
            b[0] = wav_byte(lo < hi ? lo : hi);
            b[1] = wav_byte(lo < hi ? hi : lo);
        }
    }
    // Column 0's time, and the trigger's column place (trig_at). Stock's gateware: from the window's column-to-sample map
    // where a column holds a sample or more, else the trigger at column 150 - h
    struct scope_window w;
    scope_window(&w);
    double col = tb_seconds() / 25.0, x0 = -(double)(COLS / 2 - scope_hoff_shown()) * col;
    float trig_at = (float)(COLS / 2 - scope_hoff_shown()) + 0.5f;
    if (w.step >= 1 && col * w.rate_hz > 0.99 && !w.roll) {
        col = w.step / w.rate_hz;
        x0 = ((double)w.start - w.trig) / w.rate_hz;
        trig_at = ((float)(w.trig - (double)w.start) + 0.5f) / (float)w.step;
    }
    if (w.col_s > 0) {  // our gateware knows both exactly, at every timebase
        col = w.col_s;
        x0 = -w.trig_col * col;
        trig_at = (float)w.trig_col + 0.5f;
    }
    // The columns lie by the trigger, so any sample may stand for it: the one told keeps the origin still
    struct rec r;
    struct wav_span s = {0};
    if (rec_params(chs[0], &r) && !r.roll) {
        (void)follow(&r);
        r.xorig = -(double)told * r.xinc;
        s = wav_span(Z.star, stop_in(r.len), n, r.len);
    }
    for (int i = 0; i < nch && s.range; i++) {
        s.range = wav_columns(cols + i * SCOPE_SCREEN_POINTS, COLS, buf + (uint32_t)i * 2U * s.sent, &s, told, trig_at,
                              (float)(r.xinc / col));
    }
    if (!s.range) {
        r.xinc = col;
        r.xorig = x0;
        s = (struct wav_span){0, COLS, 1, COLS, false};
        buf = cols;
    }
    if (running()) Z.seq++;  // the readout waits for a new capture
    scpi_out_str(out, "#9000000000");
    size_t text0 = out->len;
    scpi_out_int(out, (long)Z.seq);
    scpi_out_str(out, nch == 2 ? ",2\n" : ",1\n");
    for (int i = 0; i < nch; i++) {
        r.yinc = counts_vdiv(&c[i], c[i].range) * 3.0 / 80.0;  // of the points' counts
        r.yorg = (double)c[i].pos * 16.0 / 15.0;
        scpi_out_str(out, chs[i] == 2 ? "CHAN2," : "CHAN1,");
        put_pre(out, &r, WAV_PEAK, s.sent, s.stride, s.first);
        scpi_out_str(out, "\n");
    }
    if (out->overflow) return SCPI_ERR_TOO_MUCH_DATA;
    uint32_t bytes = (uint32_t)nch * 2U * s.sent;
    block_len(out, (uint32_t)(out->len - text0) + bytes);
    out->ext = buf;
    out->ext_len = bytes;
    return SCPI_OK;
}

static int q_env(const scpi_req_t *req, scpi_out_t *out) {
    uint32_t n;
    int e = buckets(req, 1500, 4000, &n);  // 4000 buckets of two samples at most
    if (e) return e == ERR_RANGE ? reply_nan(out, e) : e;
    return frame_reply(out, n, true);
}

static int q_meas(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const choices[] = {"SCReen", "RECord", NULL};
    struct rec r;
    int basis = 0;
    if (req->params[0]) {
        basis = scpi_param_choice(req->params, choices);
        if (basis < 0) return SCPI_ERR_ILLEGAL_VALUE;
    }
    if (!ready()) return reply_nan(out, ERR_NO_DATA);
    int e = lease_take();  // OpenOSC: the leased record, as WAV:SEQ? names it; described once it is taken
    if (e) return reply_nan(out, e);
    if (!rec_params(Z.source, &r)) return reply_nan(out, ERR_NO_DATA);
    struct wav_span s = wav_span(basis ? 1 : Z.star, basis ? 0 : stop_in(r.len), 0, r.len);
    if (!s.range) return reply_nan(out, ERR_RANGE);
    struct wav_meas m;
    if (!deep_measure(Z.source, s.first, s.end, r.rate, r.vdiv, r.pos, &m)) return reply_nan(out, ERR_NO_DATA);
    for (int i = 0; i < 15; i++) {
        if (i) scpi_out_str(out, ",");
        if (m.v[i] != m.v[i]) scpi_out_str(out, "NAN");
        else scpi_out_sci(out, (double)m.v[i], 7);
    }
    scpi_out_str(out, m.clipped ? ",1," : ",0,");
    scpi_out_str(out, m.edge ? "EDGE" : "NONE");
    return SCPI_OK;
}

// --- grouped queries -----------------------------------------------------------------------------------------

// OpenOSC's ACQ:STAT? and ACQ:SETT?: the single queries' replies in its order, '|' between them; what we don't have (its
// capture progress) reads NAN. The order is the format: hosts split by position.
struct field {
    scpi_query_fn query;
    uint8_t ch;   // CHANnel<n>, 0 for none
    uint8_t ctx;  // the single query's in cmds[]
};

static const struct field stat_fields[] = {
    {q_tstat, 0, 0}, {q_tswe, 0, 0}, {q_srat, 0, 0}, {q_interleave_state, 0, 0}, {q_nan, 0, 0},
    {q_fcnt, 1, 0},  {q_fcnt, 2, 0}, {q_fcnt, 0, 1}, {q_int, 0, 0},
};

static const struct field sett_fields[] = {
    {q_tscal, 0, 0}, {q_toffs, 0, 0}, {q_tsour, 0, 0}, {q_tslop, 0, 0}, {q_tlev, 0, 0},  {q_nrej, 0, 0},  {q_tpos, 0, 0},
    {q_mdep, 0, 0},  {q_roll, 0, 0},  {q_interleave, 0, 0}, {q_disp, 1, 0},  {q_coup, 1, 0},  {q_prob, 1, 0},  {q_scal, 1, 0},
    {q_offs, 1, 0},  {q_disp, 2, 0},  {q_coup, 2, 0},  {q_prob, 2, 0},  {q_scal, 2, 0},  {q_offs, 2, 0},  {q_tmode, 0, 0},
    {q_twhen, 0, 0}, {q_ttime, 0, 0}, {q_ttime, 0, 1}, {q_tband, 0, 0}, {q_tband, 0, 1},
    {q_unit, 1, 0},  {q_unit, 2, 0},  // last: hosts that split by position keep their fields
};

SLOW static int q_group(const scpi_req_t *req, scpi_out_t *out) {
    const struct field *f = req->ctx ? sett_fields : stat_fields;
    size_t n = req->ctx ? sizeof sett_fields / sizeof *f : sizeof stat_fields / sizeof *f;
    grouped = true;
    for (size_t i = 0; i < n; i++, f++) {
        scpi_req_t one = {.suffix = {f->ch, 1, 1, 1}, .nsuffix = f->ch != 0, .params = "", .ctx = (void *)(uintptr_t)f->ctx};
        if (i) scpi_out_str(out, "|");
        size_t mark = out->len;
        if (f->query(&one, out) != SCPI_OK) {
            out->len = mark;
            reply_nan(out, ERR_NO_DATA);
        }
    }
    grouped = false;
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
    {":SYSTem:PROFile", s_prof, q_prof, NULL},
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
    {":WAVeform:SPECtrum:DISTortion", NULL, q_nan, NULL},  // OpenOSC e9f1539f: THD+N, SINAD of its FFT; none here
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
    {":TRIGger:POLarity", s_tslop, q_tslop, NULL},  // OpenOSC's: the qualified kinds' polarity, EDGE:SLOP's setting
    {":TRIGger:WHEN", s_twhen, q_twhen, NULL},
    {":TRIGger:TIME:LOWer", s_ttime, q_ttime, NULL},
    {":TRIGger:TIME:UPPer", s_ttime, q_ttime, (void *)1},
    {":TRIGger:LEVel:LOW", s_tband, q_tband, NULL},
    {":TRIGger:LEVel:HIGH", s_tband, q_tband, (void *)1},
    {":TRIGger:HOLDoff", s_thold, q_thold, NULL},
    {":TRIGger:NEDGe:EDGE", s_tnth, q_tnth, NULL},
    {":TRIGger:EDGE:NREJect", s_nrej, q_nrej, NULL},
    {":TRIGger:POSition", s_tpos, q_tpos, NULL},
    {":TIMebase:SCALe", s_tscal, q_tscal, NULL},
    {":TIMebase:OFFSet", s_toffs, q_toffs, NULL},
    {":CHANnel#:DISPlay", s_disp, q_disp, NULL},
    {":CHANnel#:COUPling", s_coup, q_coup, NULL},
    {":CHANnel#:BWLimit", s_bwl, q_bwl, NULL},
    {":CHANnel#:PROBe", s_prob, q_prob, NULL},
    {":CHANnel#:SCALe", s_scal, q_scal, NULL},
    {":CHANnel#:OFFSet", s_offs, q_offs, NULL},
    {":CHANnel#:UNITs", s_unit, q_unit, NULL},
    {":ACQuire:SRATe", NULL, q_srat, NULL},
    {":ACQuire:MDEPth", s_mdep, q_mdep, NULL},
    {":ACQuire:ROLL", s_roll, q_roll, NULL},
    {":ACQuire:INTerleave", s_only, q_interleave, (void *)"AUTO"},
    {":ACQuire:INTerleave:STATe", NULL, q_interleave_state, NULL},
    // NAN on purpose: stock's gateware doesn't tell, and under ours a record read restarts the capture (docs/panel.md)
    {":ACQuire:PROGress", NULL, q_nan, NULL},
    {":ACQuire:STATus", NULL, q_group, NULL},
    {":ACQuire:SETTings", NULL, q_group, (void *)1},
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

SLOW void zoyi_scpi_register(const char *version, volatile uint32_t *inject_key) {
    memset(&Z, 0, sizeof Z);
    Z.source = 1;
    Z.version = version;
    Z.inject_key = inject_key;
    memset(&F, 0, sizeof F);
    memset(&L, 0, sizeof L);
    SCPI_REGISTER(cmds);
    scpi_before_set(before_set);
}

static bool owed(void) { return F.active || S.active; }  // a block still going out

SLOW void zoyi_scpi_key(void) {
    if (L.on && owed()) L.ending = true;
    else lease_drop();
}

void zoyi_scpi_poll(uint32_t now) {
    if (!L.on) return;
    bool slow = owed() && !L.ending;  // a host reading its block slowly keeps its record, until a key
    if (now - L.at >= (slow ? LEASE_FRAME_MS : LEASE_IDLE_MS) || modes_current() != MODE_SCOPE) lease_drop();
}
