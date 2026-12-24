// The generator over SCPI in OpenOSC's names (SOURce:FUNCtion|FREQuency|VOLTage|PULSe:DCYCle, OUTPut), on gen.c; our
// additions (offset, ramp symmetry, the UART test source, the pulse shapes) under SOURce where OpenOSC has none.
#include "gen_scpi.h"

#include <stdint.h>

#include "gen.h"
#include "genuser.h"
#include "genwave.h"
#include "oscfmt.h"
#include "scpi.h"

#define ERR_CONFLICT -221
#define ERR_RANGE -222
#define ERR_HARDWARE -241
#define ERR_STATE -221

// OpenOSC's shape words where we have the shape; PULSe is ours (its duty: SOURce:PULSe:DCYCle). ARBitrary plays the
// host's table (SOURce:ARBitrary:DATA) once one is loaded, or the library shape SOURce:ARBitrary:WAVE picks.
// TIMed is ours: the pulse of SOURce:TIMed:HIGH and LOW
static const char *const shape_names[] = {"SINusoid", "SQUare", "RAMP", "PULSe", "TRIangle", "HALF", "POSitive", "ARBitrary", "TIMed", NULL};
enum { SHAPE_ARB_WORD = 7, SHAPE_TIMED_WORD };
_Static_assert(GEN_TRI == 4, "the words up to TRIangle are gen.h's shapes");
static const char *const shape_replies[] = {"SIN", "SQU", "RAMP", "PULS", "TRI", "ARB", "TIM"};
_Static_assert(sizeof shape_replies / sizeof shape_replies[0] == GEN_SHAPES, "a reply per shape");

// The library's words: genwave_names in capitals (genwave.h's order), then USER, the host's table
static const char *const wave_words[] = {"STAIRUP", "STAIRDN", "STAIRUD", "EXPRISE", "EXPFALL", "LOG", "SINC", "GAUSS",
                                         "LORENTZ", "HSINE", "AMPALT", "ATTALT", "BESSELJ", "BESSELY", "USER", NULL};
_Static_assert(sizeof wave_words / sizeof wave_words[0] == GENWAVE_COUNT + 2, "a word per library shape, and USER");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "SOUR:ARB:DATA? sends the codes as they lie in RAM");

static bool user_plays(void) { return gen_shape_now() == GEN_ARB && gen_user(); }

// A shape leaves the output as it is (OpenOSC; stock's :FUNCtion turned it on)
static int s_shape(const scpi_req_t *req) {
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    int c = scpi_param_choice(req->params, shape_names);
    if (c < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (c == SHAPE_ARB_WORD) c = GEN_ARB;
    else if (c == SHAPE_TIMED_WORD) c = GEN_TIMED;
    else if (c > GEN_TRI) return ERR_HARDWARE;  // OpenOSC's shapes we have not built
    return gen_select_shape((enum gen_shape)c) ? SCPI_OK : ERR_RANGE;
}

static int q_shape(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    enum gen_shape s = gen_shape_now();
    scpi_out_str(out, shape_replies[s < GEN_SHAPES ? s : 0]);
    return SCPI_OK;
}

static int s_wave(const scpi_req_t *req) {
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    int c = scpi_param_choice(req->params, wave_words);
    if (c < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (c == GENWAVE_USER) return gen_set_user() ? SCPI_OK : ERR_CONFLICT;  // no table loaded
    return gen_set_arb(c) ? SCPI_OK : ERR_RANGE;
}

static int q_wave(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    int w = gen_user() ? GENWAVE_USER : gen_arb();
    scpi_out_str(out, wave_words[w >= 0 && w <= GENWAVE_USER ? w : 0]);
    return SCPI_OK;
}

enum { G_FREQ, G_AMP, G_OFFSET };

static int s_value(const scpi_req_t *req) {
    double v;
    int what = (int)(intptr_t)req->ctx;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!oscfmt_parse(req->params, what == G_FREQ ? "Hz" : "V", &v)) return SCPI_ERR_DATA_TYPE;
    if (what == G_FREQ && gen_shape_now() == GEN_TIMED) return ERR_CONFLICT;  // its times set it
    bool ok = what == G_FREQ ? gen_set_out_freq(v)  // the host's table: the rate that repeats it at v
              : what == G_AMP ? gen_set_amplitude(oscfmt_round(v * 1e3))
                              : gen_set_offset(oscfmt_round(v * 1e3));
    return ok ? SCPI_OK : ERR_RANGE;
}

// Hz (the host's table and the timed pulse: what it repeats at); Vpp and volts at the load (OUTP:LOAD)
static int q_value(const scpi_req_t *req, scpi_out_t *out) {
    int what = (int)(intptr_t)req->ctx;
    double f = user_plays() || gen_shape_now() == GEN_TIMED ? gen_out_freq() : gen_freq();
    scpi_out_sci(out, what == G_FREQ ? f : (what == G_AMP ? gen_amplitude_mv() : gen_offset_mv()) * 1e-3, 6);
    return SCPI_OK;
}

// SOURce:ARBitrary:DATA's block comes through scpi_chan.c (USB). A line reaches this only on USART0, which carries
// no binary (XON/XOFF are taken out, LF ends a line): a block there is -168, any other argument -104
static int s_data(const scpi_req_t *req) {
    const char *p = req->params;
    if (!p[0]) return SCPI_ERR_MISSING_PARAM;
    return p[0] == '#' && p[1] >= '0' && p[1] <= '9' ? CHAN_ERR_BLOCK_NOT_ALLOWED : SCPI_ERR_DATA_TYPE;
}

// The table as loaded, the same block (#10: none)
static int q_data(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (genuser_points()) scpi_out_block(out, genuser_codes(), genuser_points() * 2U);
    else scpi_out_str(out, "#10");
    return SCPI_OK;
}

static int q_points(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, (long)genuser_points());
    return SCPI_OK;
}

static int q_source(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const names[] = {"NONE", "FILE", "REM"};
    scpi_out_str(out, names[genuser_source() <= GENUSER_REMOTE ? genuser_source() : 0]);
    return SCPI_OK;
}

// Whole samples a second, OpenOSC's 1 S/s up to GENUSER_RATE_MAX here; kept while another shape plays
static int s_srate(const scpi_req_t *req) {
    double v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_number(req->params, &v, NULL)) return SCPI_ERR_DATA_TYPE;
    return gen_set_srate(v) ? SCPI_OK : ERR_RANGE;
}

static int q_srate(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, (long)gen_srate());
    return SCPI_OK;
}

static int block_end(const void *owner) {
    int e = genuser_end(owner);
    if (!e) gen_user_loaded();
    return e;
}

const struct chan_block_cmd gen_scpi_arb_block = {":SOURce:ARBitrary:DATA", genuser_begin, genuser_data, block_end,
                                                  genuser_abort};

static int percent(const scpi_req_t *req, long *v) {
    double d;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!oscfmt_parse(req->params, "%", &d)) return SCPI_ERR_DATA_TYPE;
    *v = oscfmt_round(d);
    return SCPI_OK;
}

static int s_duty(const scpi_req_t *req) {  // the pulse's high time, 1-99 %
    long v;
    int e = percent(req, &v);
    return e ? e : gen_set_duty((int)v) ? SCPI_OK : ERR_RANGE;
}

static int q_duty(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, gen_duty());
    return SCPI_OK;
}

static int s_sym(const scpi_req_t *req) {  // the ramp's rising part, 0-100 %
    long v;
    int e = percent(req, &v);
    return e ? e : gen_set_symmetry((int)v) ? SCPI_OK : ERR_RANGE;
}

static int q_sym(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, gen_symmetry());
    return SCPI_OK;
}

// The unit it reads best in: the largest that gives it whole to the thousandth, from 1 up; else the smallest that holds it
static struct gentime time_of(uint64_t ns) {
    for (uint32_t u = GENTIME_S + 1U; u-- > 0;) {
        uint64_t one = u == GENTIME_S ? 1000000U : u == GENTIME_MS ? 1000U : 1U;
        if (ns >= 1000U * one && ns % one == 0 && ns / one <= GENTIME_MILLI_MAX) return (struct gentime){(uint32_t)(ns / one), u};
    }
    uint64_t one = ns / 1000U < GENTIME_MILLI_MAX ? 1000U : 1000000U;
    return (struct gentime){(uint32_t)((ns + one / 2U) / one), one == 1000U ? GENTIME_MS : GENTIME_S};
}

static int s_time(const scpi_req_t *req) {  // the timed pulse's high (ctx 1) or low time, 1 us to 9999.999 s
    double v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!oscfmt_parse(req->params, "s", &v)) return SCPI_ERR_DATA_TYPE;
    if (!(v > 0 && v < 10000.0)) return ERR_RANGE;  // NaN too
    uint64_t ns = (uint64_t)(v * 1e9 + 0.5);
    return ns >= GENTIME_NS_MIN && gen_set_time(req->ctx != NULL, time_of(ns)) ? SCPI_OK : ERR_RANGE;
}

static int q_time(const scpi_req_t *req, scpi_out_t *out) {
    scpi_out_sci(out, (double)gentime_ns(gen_time(req->ctx != NULL)) * 1e-9, 6);
    return SCPI_OK;
}

// SOURce:UART <baud>,"<text>": 8N1 frames as a serial-decode test source
static int s_uart(const scpi_req_t *req) {
    if (!gen_present()) return ERR_HARDWARE;
    const char *p = req->params;
    char tok[72];
    long baud;
    if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &baud)) return SCPI_ERR_DATA_TYPE;
    if (!scpi_param_next(&p, tok, sizeof tok)) return SCPI_ERR_MISSING_PARAM;
    if (gen_lent()) return ERR_STATE;  // Gen Out plays the trigger's pulse
    return gen_uart(tok, baud) ? SCPI_OK : ERR_RANGE;
}

static int s_output(const scpi_req_t *req) {
    bool on;
    if (!scpi_param_bool(req->params, &on)) return req->params[0] ? SCPI_ERR_DATA_TYPE : SCPI_ERR_MISSING_PARAM;
    if (on && !gen_present()) return ERR_HARDWARE;
    gen_output(on);
    return SCPI_OK;
}

static int q_output(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, gen_is_on());
    return SCPI_OK;
}

// OUTPut:LOAD 50|INFinity (ours, the usual SCPI form; OpenOSC has none): the load amplitude and offset are at.
// Another number is -222; with a fallback record -241.
static int s_load(const scpi_req_t *req) {
    static const char *const words[] = {"INFinity", NULL};
    long ohm;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (scpi_param_choice(req->params, words) == 0) ohm = 0;
    else if (!scpi_param_long(req->params, &ohm)) return SCPI_ERR_DATA_TYPE;
    else if (ohm != 50) return ERR_RANGE;
    return gen_set_load((unsigned)ohm) ? SCPI_OK : ERR_HARDWARE;
}

static int q_load(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (gen_load_ohm()) scpi_out_int(out, (long)gen_load_ohm());
    else scpi_out_str(out, "INF");
    return SCPI_OK;
}

// The output is always off at power-up here: OFF is the one choice (RESTore -241)
static int s_startup(const scpi_req_t *req) {
    static const char *const words[] = {"OFF", "RESTore", NULL};
    int c = scpi_param_choice(req->params, words);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return c ? ERR_HARDWARE : SCPI_OK;
}

static int q_startup(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "OFF");
    return SCPI_OK;
}

// The ZT703S DAC's level profile, codes, path and square drive: not this model's, so -241 and, asked, NAN, as OpenOSC
// answers on its other model (src/scpi/generator.cpp); zoyi_gui probes them at connect. SOUR:FUNC:MODE (the ZT703S's
// sweep and burst program: OpenOSC 3092742f) is the same: -241 on a board without them, the set form too
static int s_zt703s(const scpi_req_t *req) {
    (void)req;
    return ERR_HARDWARE;
}

static int q_zt703s(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "NAN");
    scpi_error_push(ERR_HARDWARE);
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":SOURce:FUNCtion", s_shape, q_shape, NULL},
    {":SOURce:FUNCtion:MODE", s_zt703s, q_zt703s, NULL},
    {":SOURce:ARBitrary:WAVE", s_wave, q_wave, NULL},
    {":SOURce:ARBitrary:DATA", s_data, q_data, NULL},
    {":SOURce:ARBitrary:SRATe", s_srate, q_srate, NULL},
    {":SOURce:ARBitrary:POINts", NULL, q_points, NULL},  // queries only: the set form is -113, as OpenOSC
    {":SOURce:ARBitrary:SOURce", NULL, q_source, NULL},
    {":SOURce:FREQuency", s_value, q_value, (void *)(intptr_t)G_FREQ},
    {":SOURce:VOLTage", s_value, q_value, (void *)(intptr_t)G_AMP},
    {":SOURce:VOLTage:OFFSet", s_value, q_value, (void *)(intptr_t)G_OFFSET},
    {":SOURce:PULSe:DCYCle", s_duty, q_duty, NULL},
    {":SOURce:RAMP:SYMMetry", s_sym, q_sym, NULL},
    {":SOURce:TIMed:HIGH", s_time, q_time, (void *)(intptr_t)1},
    {":SOURce:TIMed:LOW", s_time, q_time, NULL},
    {":SOURce:UART", s_uart, NULL, NULL},
    {":OUTPut", s_output, q_output, NULL},
    {":OUTPut:STARtup", s_startup, q_startup, NULL},
    {":OUTPut:LOAD", s_load, q_load, NULL},
    {":SOURce:LEVel:PROFile", s_zt703s, q_zt703s, NULL},
    {":SOURce:LEVel:LOW", s_zt703s, q_zt703s, NULL},
    {":SOURce:LEVel:HIGH", s_zt703s, q_zt703s, NULL},
    {":SOURce:LEVel:PATH", s_zt703s, q_zt703s, NULL},
    {":SOURce:SQUare:DRIVe", s_zt703s, q_zt703s, NULL},
};

void gen_scpi_register(void) { SCPI_REGISTER(cmds); }
