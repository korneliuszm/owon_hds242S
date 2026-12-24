#include "selfcal_scpi.h"

#include "board.h"
#include "ilv.h"
#include "modes.h"
#include "oscfmt.h"
#include "scope.h"
#include "scope_ui.h"
#include "scpi.h"
#include "selfcal.h"

#define ERR_STATE -221
#define ERR_HARDWARE -241

// The run number of the last SYST:CAL:ZERO and whether it asked HARDware: the menu's zero reads SZERO (inputs open)
static uint32_t zero_run;
static bool zero_hard;

// :SYSTem:TRIM:RUN IMAGe: the image step, as the menu runs it but without the prompts: the caller has connected Gen Out
// to CH1. The zero step is OpenOSC's SYST:CAL:ZERO. Only on the scope screen; SYST:CAL:STAT? and :MESSage? follow it.
static int s_run(const scpi_req_t *req) {
    static const char *const steps[] = {"IMAGe", NULL};
    if (scpi_param_choice(req->params, steps) < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (modes_current() != MODE_SCOPE) return SCPI_ERR_EXEC;
    return scope_ui_trim_start(SELFCAL_IMAGE, board_millis()) ? SCPI_OK : SCPI_ERR_EXEC;
}

// SYST:CAL:ZERO HARDware|SOFTware (OpenOSC): inputs grounded or open; our zero step takes either
static int s_cal_zero(const scpi_req_t *req) {
    static const char *const kinds[] = {"HARDware", "SOFTware", NULL};
    int c = scpi_param_choice(req->params, kinds);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (modes_current() != MODE_SCOPE) return ERR_STATE;
    uint32_t before = selfcal_runs();
    bool ok = scope_ui_trim_start(SELFCAL_ZERO, board_millis());
    if (selfcal_runs() != before) {  // begun, or refused by selfcal itself (a run, as OpenOSC's)
        zero_run = selfcal_runs();
        zero_hard = c == 0;
    }
    return ok ? SCPI_OK : ERR_STATE;
}

static int s_abort(const scpi_req_t *req) {
    if (req->params[0]) return SCPI_ERR_PARAM_NOT_ALLOWED;
    selfcal_cancel();
    return SCPI_OK;
}

// OpenOSC's gain calibration and ZT703S interleave offset: no such procedure here (we never write calibration)
static int s_none(const scpi_req_t *req) {
    (void)req;
    return ERR_HARDWARE;
}

// A query that fails answers NAN and queues the error, as OpenOSC's error(code, true)
static int nan_error(scpi_out_t *out, int code) {
    scpi_out_str(out, "NAN");
    scpi_error_push(code);
    return SCPI_OK;
}

// SYST:CAL:ZERO? (OpenOSC 33ca6f70): the zero in force, HARD, SOFT or FACT. Ours is the position DAC's trims, a hardware
// zero: HARD while any zero trim is in use (the unit's own tag, applied at boot), else FACT. There is no software zero, so
// never SOFT.
static int q_cal_zero(const scpi_req_t *req, scpi_out_t *out) {
    if (req->params[0]) return nan_error(out, SCPI_ERR_PARAM_NOT_ALLOWED);
    const struct ilv_cal *t = scope_ilv();
    bool trimmed = false;
    for (int r = 0; r < ILV_RANGES; r++) trimmed = trimmed || t->r[r].zero[0] || t->r[r].zero[1];
    scpi_out_str(out, trimmed ? "HARD" : "FACT");
    return SCPI_OK;
}

// SYST:CAL:GAIN? <ch>,<V/div at the input> (OpenOSC 33ca6f70): the stored gain factor and whether it is in use. We keep no
// gain profile and never write calibration, so every range of the two channels answers OpenOSC's unmeasured, unused
// `1.00000000,0`. The ranges are this model's (10 mV to 10 V/div, `scope_range_mv`), as `500mV` or `0.5`; another
// channel or range is NAN and -222, a missing or extra field -109 or -108, a field that is no number -104.
static int q_cal_gain(const scpi_req_t *req, scpi_out_t *out) {
    unsigned fields = 1;
    for (const char *p = req->params; *p; p++) fields += *p == ',';
    if (fields != 2) return nan_error(out, fields < 2 ? SCPI_ERR_MISSING_PARAM : SCPI_ERR_PARAM_NOT_ALLOWED);
    const char *p = req->params;
    char tok[24];
    double ch = 0, volts = 0;
    for (int i = 0; i < 2; i++) {  // as OpenOSC: an empty field is missing, one that is no number -104
        if (!scpi_param_next(&p, tok, sizeof tok) || !tok[0]) return nan_error(out, SCPI_ERR_MISSING_PARAM);
        if (!(i ? oscfmt_parse(tok, "V", &volts) : scpi_param_number(tok, &ch, NULL))) return nan_error(out, SCPI_ERR_DATA_TYPE);
    }
    bool range = false;
    long mv = oscfmt_round(volts * 1000.0);
    double off = volts * 1000.0 - (double)mv;  // a whole number of mV, as OpenOSC's voltageRange
    for (int r = 0; r < ILV_RANGES; r++) range = range || (mv > 0 && (uint32_t)mv == scope_range_mv(r));
    range = range && off <= 1e-6 && off >= -1e-6;
    if ((ch != 1.0 && ch != 2.0) || !range) return nan_error(out, -222);
    scpi_out_str(out, "1.00000000,0");
    return SCPI_OK;
}

// SYST:CAL:STAT? kind,state,result,percent,run as OpenOSC; kind IMAGE (ours) for the image step
static int q_cal_state(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const results[] = {"NONE", "RUN", "COMPLETE", "CANCELLED", "BUSY", "INPUT", "TIMEOUT", "HARDWARE"};
    if (req->params[0]) {  // as OpenOSC: NAN and the error
        scpi_out_str(out, "NAN");
        scpi_error_push(SCPI_ERR_PARAM_NOT_ALLOWED);
        return SCPI_OK;
    }
    uint32_t runs = selfcal_runs();
    const char *kind = !runs                                  ? "NONE"
                       : selfcal_step_now() == SELFCAL_IMAGE  ? "IMAGE"
                       : zero_run == runs && zero_hard        ? "HZERO"
                                                              : "SZERO";
    scpi_out_str(out, kind);
    scpi_out_str(out, selfcal_active() ? ",RUN," : ",IDLE,");
    scpi_out_str(out, results[selfcal_result()]);
    scpi_out_str(out, ",");
    scpi_out_int(out, runs ? selfcal_progress() / 10 : 0);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)runs);
    return SCPI_OK;
}

// :SYSTem:TRIM:CLEar: the zero and 5A trims back to zero (stock's registers), not while a step runs
static int s_clear(const scpi_req_t *req) {
    (void)req;
    if (selfcal_active()) return SCPI_ERR_EXEC;
    selfcal_reset_trims();
    return SCPI_OK;
}

// Why the last run stopped or what it did, on one line (its lines joined with "; ")
static int q_message(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    for (const char *p = selfcal_message(); *p; p++) {
        if (*p == '\n') scpi_out_str(out, "; ");
        else scpi_out_bytes(out, p, 1);
    }
    return SCPI_OK;
}

// One entry per range, 10 mV first, joined with ';':
// <zero CH1>,<zero CH2>,<5A>,<offset CH1 0.1 mV>,<offset CH2 0.1 mV>,<noise CH1>,<noise CH2>,<image before>,<image after>,<flags>
// The trims and the offsets they remove are the stored ones; the quiet inputs' noise (peak-peak counts), the image levels
// (tenths of dB below the tone, 32767: not measured since power-on) and flags (1 zero measured, 2 image measured, 4 5A
// copied, 8 at its limit) are from the last runs.
static int q_results(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    const struct ilv_cal *t = scope_ilv();
    const struct selfcal_report *rp = selfcal_report();
    for (int r = 0; r < ILV_RANGES; r++) {
        if (r) scpi_out_str(out, ";");
        scpi_out_int(out, t->r[r].zero[0]);
        scpi_out_str(out, ",");
        scpi_out_int(out, t->r[r].zero[1]);
        scpi_out_str(out, ",");
        scpi_out_int(out, t->r[r].d5a);
        for (int ch = 1; ch <= 2; ch++) {
            float dpc = scope_dac_per_count(ch, r);
            scpi_out_str(out, ",");
            scpi_out_int(out, dpc > 0 ? selfcal_offset_uv(t->r[r].zero[ch - 1], dpc, scope_range_mv(r)) / 100 : 0);
        }
        for (int ch = 0; ch < 2; ch++) {
            scpi_out_str(out, ",");
            scpi_out_int(out, rp->r[r].noise_pp[ch]);
        }
        scpi_out_str(out, ",");
        scpi_out_int(out, rp->r[r].db_before);
        scpi_out_str(out, ",");
        scpi_out_int(out, rp->r[r].db_after);
        scpi_out_str(out, ",");
        scpi_out_int(out, rp->r[r].flags);
    }
    return SCPI_OK;
}

// This unit's tag, six hex digits: the trims carry it and are refused on another unit (scope.c)
static int q_unit(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    uint32_t t = scope_unit_tag();
    for (int sh = 20; sh >= 0; sh -= 4) scpi_out_bytes(out, &"0123456789ABCDEF"[t >> sh & 15U], 1);
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":SYSTem:CALibration:ZERO", s_cal_zero, q_cal_zero, NULL},
    {":SYSTem:CALibration:ABORt", s_abort, NULL, NULL},
    {":SYSTem:CALibration:STATe", NULL, q_cal_state, NULL},
    {":SYSTem:CALibration:GAIN", s_none, q_cal_gain, NULL},
    {":SYSTem:CALibration:GAIN:PROCeed", s_none, NULL, NULL},
    {":SYSTem:CALibration:GAIN:SAVE", s_none, NULL, NULL},
    {":SYSTem:CALibration:INTerleave", s_none, NULL, NULL},
    {":SYSTem:TRIM:RUN", s_run, NULL, NULL},
    {":SYSTem:TRIM:CLEar", s_clear, NULL, NULL},
    {":SYSTem:TRIM:MESSage", NULL, q_message, NULL},
    {":SYSTem:TRIM:RESults", NULL, q_results, NULL},
    {":SYSTem:TRIM:UNIT", NULL, q_unit, NULL},
};

void selfcal_scpi_register(void) { SCPI_REGISTER(cmds); }
