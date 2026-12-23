// The scope's own commands where OpenOSC has none (its names: zoyi_scpi.c): trigger coupling, the FPGA's per-item
// measurements and its screen readout (debug). Stock's :HORizontal, :CHn, :TRIGger:SINGle, :DATa:WAVe went 2026-11-30.
#include "osc_scpi.h"

#include <stdint.h>

#include "decode_scpi.h"
#include "dlog_app.h"
#ifdef BOARD_HDS242S_V12
#include "mbdiag.h"
#endif
#include "deepread.h"
#include "oscfmt.h"
#include "scope.h"
#include "scpi.h"

#define ERR_HARDWARE -241  // the gateware has none

// Trigger coupling as the menu (stock's 0801C530: DC, AC, then levels and 0x2F); LFReject is Keysight's word, our
// gateware only. enum scope_trig_coupling's order
static const char *const coupling_names[] = {"DC", "AC", "LFReject", NULL};

static int q_trig_coupling(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_trigger t;
    scope_trigger(&t);
    scpi_out_str(out, t.coupling == SCOPE_TC_LFREJ ? "LFR" : coupling_names[t.coupling]);
    return SCPI_OK;
}

static int s_trig_coupling(const scpi_req_t *req) {
    int c = scpi_param_choice(req->params, coupling_names);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    return scope_set_coupling((enum scope_trig_coupling)c) ? SCPI_OK : ERR_HARDWARE;
}

// The FPGA's measurement registers, scaled in oscfmt.c (formats: docs/scpi.md "Scope")
static int q_meas(const scpi_req_t *req, scpi_out_t *out) {
    int ch = req->nsuffix ? req->suffix[0] : 1;
    if (ch != 1 && ch != 2) return SCPI_ERR_ILLEGAL_VALUE;
    struct scope_meas m;
    scope_measure(ch, &m);
    oscfmt_measure(out, (enum oscfmt_item)(intptr_t)req->ctx, &m);
    return SCPI_OK;
}

// :DEBug:WAVe:SCReen<n>? the FPGA's screen readout (300 max, min pairs, int8 counts) as an IEEE block, for comparing it
// with the record (Tools-Bench deepcheck.py); the record itself is WAV:DATA?
_Static_assert(SCOPE_SCREEN_POINTS <= DEEP_REPLY_CAP, "below the meter's trend");

static int q_screen(const scpi_req_t *req, scpi_out_t *out) {
    int ch = req->nsuffix ? req->suffix[0] : 1;
    if (ch != 1 && ch != 2) return SCPI_ERR_ILLEGAL_VALUE;
    int8_t *wave = deep_buffer();
    int n = scope_read_screen(ch, wave, SCOPE_SCREEN_POINTS);
    if (n < 0) return SCPI_ERR_EXEC;
    scpi_out_block(out, wave, (size_t)n);
    return SCPI_OK;
}

#define MEAS(name, item) {":MEASure:CHANnel#:" name, NULL, q_meas, (void *)(intptr_t)(item)}

static const scpi_cmd_t cmds[] = {
    {":TRIGger:COUPling", s_trig_coupling, q_trig_coupling, NULL},
    {":DEBug:WAVe:SCReen#", NULL, q_screen, NULL},
    MEAS("MAXimum", OSCFMT_MAX),     MEAS("MINimum", OSCFMT_MIN),
    MEAS("PKPK", OSCFMT_PKPK),       MEAS("VAMP", OSCFMT_VAMP),
    MEAS("AVERage", OSCFMT_AVERAGE), MEAS("RMS", OSCFMT_RMS),
    MEAS("FREQuency", OSCFMT_FREQ),  MEAS("PERiod", OSCFMT_PERIOD),
    MEAS("PWIDth", OSCFMT_PWIDTH),   MEAS("NWIDth", OSCFMT_NWIDTH),
    MEAS("RTIMe", OSCFMT_RTIME),     MEAS("FTIMe", OSCFMT_FTIME),
};

void osc_scpi_register(void) {
    SCPI_REGISTER(cmds);
    decode_scpi_register();  // ours: serial decode
#ifdef BOARD_HDS242S_V12
    mb_register();
#endif
    dlog_app_register();     // ours: its log in the data flash
}
