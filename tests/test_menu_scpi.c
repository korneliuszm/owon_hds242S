// menu_scpi.c: menu rows over SCPI (OpenOSC's <menu>:CONT, ANAL:ACT and our own commands), against a fake menu store
#include <stdio.h>
#include <string.h>

#include "menu_scpi.h"
#include "meter.h"
#include "modes.h"
#include "scope_ui.h"
#include "scpi.h"
#ifdef BOARD_HDS242S_V12
#include "fft_app.h"
#endif
#include "ui/menu_scope.h"

static int checks, fails;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                     \
        }                                                                \
    } while (0)

// menu_scope.c's lists (the test links only menu_scpi.c)
const char *const ui_input_names[] = {"DC", "AC", "GND", 0};
const char *const ui_probe_names[] = {"1X", "10X", "100X", "1000X", 0};
const char *const ui_vdiv_names[] = {"10mV", "20mV", "50mV", "100mV", "200mV", "500mV", "1V", "2V", "5V", "10V", 0};
const char *const ui_span_names[] = {"Screen", "Record", 0};
const char *const ui_warn_colours[] = {"Red", "Orange", "Yellow", "Pink", "Violet", "Blue", "Green", "White", 0};
static bool hv_on = true;
static unsigned hv_v[2] = {60, 30}, hv_col;
bool meter_ui_hv_on(void) { return hv_on; }
unsigned meter_ui_hv_volts(bool ac) { return hv_v[ac]; }
unsigned meter_ui_hv_colour(void) { return hv_col; }
void meter_ui_set_hv_on(bool on) { hv_on = on; }
bool meter_ui_set_hv_volts(bool ac, unsigned v) { return v >= 10 && v <= 250 && (hv_v[ac] = v, true); }
bool meter_ui_set_hv_colour(unsigned c) { return c < 8 && (hv_col = c, true); }
static unsigned dbm_ref;
unsigned meter_ui_dbm_ref(void) { return dbm_ref; }
bool meter_ui_set_dbm_ref(unsigned r) { return r < 3 && (dbm_ref = r, true); }
static bool diode_beep;
void meter_set_diode_beep(bool on) { diode_beep = on; }
bool meter_diode_beep(void) { return diode_beep; }

static int32_t store[256];
static bool greyed[256];
static int sets, acts, last_act, stats_cleared;
static bool busy, refuse_act, have_reading, rel;
static enum app_mode mode = MODE_SCOPE;
int32_t scope_ui_setting(uint16_t id) { return store[id & 0xFF]; }
static bool refuse_vdiv;
void scope_ui_set_setting(uint16_t id, int32_t v) {
    if (refuse_vdiv && id == UI_CH2_VDIV) return;
    store[id & 0xFF] = v;
    sets++;
}
bool scope_ui_setting_enabled(uint16_t id) { return !greyed[id & 0xFF]; }
static int32_t (*rows_get)(uint16_t);  // power_scpi.c's hook for SYST:SET's scope paths
static void (*rows_set)(uint16_t, int32_t);
void power_scpi_rows(int32_t (*get)(uint16_t id), void (*set)(uint16_t id, int32_t v)) {
    rows_get = get;
    rows_set = set;
}
bool scope_ui_busy(void) { return busy; }
bool scope_ui_analyze(enum scope_ui_action a) {
    acts++;
    last_act = (int)a;
    return !refuse_act;
}
enum app_mode modes_current(void) { return mode; }
void meter_session(struct meter_session *s) {
    memset(s, 0, sizeof *s);
    s->rel = rel;
}
bool meter_rel(bool on) {
    if (on && !have_reading) return false;
    rel = on;
    return true;
}
void meter_clear_stats(void) { stats_cleared++; }
static bool logging, no_chip;
static unsigned log_interval, log_starts;
uint32_t board_millis(void) { return 1234; }
bool logs_app_meter_log(void) { return logging; }
bool logs_app_set_meter_log(bool on, uint32_t now) {
    if (on && no_chip) return false;
    log_starts += on && now == 1234;
    logging = on;
    return true;
}
unsigned logs_app_interval(void) { return log_interval; }
void logs_app_set_interval(unsigned i) { log_interval = i; }

#ifdef BOARD_HDS242S_V12
static struct fft_info fake_fft;
void fft_app_info(struct fft_info *i) { *i = fake_fft; }
#endif

static char tb[512];
static const char *q(const char *line) {
    static char lb[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = tb, .cap = sizeof tb - 1};
    strcpy(lb, line);
    if (!scpi_execute(lb, strlen(lb), &out)) return "";
    while (out.len && tb[out.len - 1] == '\n') out.len--;
    tb[out.len] = 0;
    return tb;
}
static int err(void) { return scpi_error_pop(); }

int main(void) {
    scpi_init("TEST", "0");
    menu_scpi_register();
    CHECK(rows_get == scope_ui_setting && rows_set == scope_ui_set_setting);

#ifdef BOARD_HDS242S_V12
    // the FFT view's rows and queries
    q(":FFT:DISP ON"), q(":FFT:SOUR CHAN2"), q(":FFT:WIND BLAC"), q(":FFT:UNIT LIN"), q(":FFT:MARK CURS");
    CHECK(store[UI_FFT_SHOW & 0xFF] == 1 && store[UI_FFT_SOURCE & 0xFF] == 1 && store[UI_FFT_WINDOW & 0xFF] == 1);
    CHECK(store[UI_FFT_UNIT & 0xFF] == 1 && store[UI_FFT_MARKER & 0xFF] == 1);
    CHECK(!strcmp(q(":FFT:WIND?"), "BLAC") && !strcmp(q(":FFT:UNIT?"), "LIN") && !strcmp(q(":FFT:DISP?"), "1"));
    q(":FFT:POIN 2048");
    CHECK(store[UI_FFT_POINTS & 0xFF] == 1 && !strcmp(q(":FFT:POIN?"), "2048"));
    q(":FFT:POIN 1000");
    CHECK(err() == -222);
    q(":FFT:REF 20");
    CHECK(store[UI_FFT_REF & 0xFF] == 3);
    q(":FFT:REF -40");
    CHECK(store[UI_FFT_REF & 0xFF] == 9);
    q(":FFT:REF 15");
    CHECK(err() == -222);
    q(":FFT:RANG 0.5");
    CHECK(store[UI_FFT_RANGE & 0xFF] == 5);
    q(":FFT:RANG AUTO");
    CHECK(store[UI_FFT_RANGE & 0xFF] == 0);
    fake_fft = (struct fft_info){.state = FFT_OK, .n = 4096, .rate_hz = 1e6f, .peak_ok = true, .peak_hz = 1000.5f,
                                 .peak_db = -9.5f, .peak_v = 0.335f, .cur_hz = 2000, .cur_db = -20, .cur_v = 0.1f};
    CHECK(!strcmp(q(":FFT:PEAK?"), "1.000500e+03,-9.50000e+00,3.35000e-01"));
    CHECK(!strcmp(q(":FFT:MARK:DATA?"), "2.000000e+03,-2.00000e+01,1.00000e-01"));
    CHECK(!strcmp(q(":FFT:INFO?"), "OK,4096,1.000000e+06"));
    fake_fft.state = FFT_SLOW;
    CHECK(!strncmp(q(":FFT:PEAK?"), "9.91e+37", 8) && !strncmp(q(":FFT:INFO?"), "SLOW,", 5));
#endif

    // our own rows
    q(":ACQ:TYPE PEAK");
    CHECK(store[UI_ACQ_MODE] == 1 && !strcmp(q(":ACQ:TYPE?"), "PEAK"));
    q(":ACQuire:TYPE normal");
    CHECK(store[UI_ACQ_MODE] == 0 && !strcmp(q(":ACQ:TYPE?"), "NORM"));
    q(":ACQ:TYPE AVER");  // averaging is not built
    CHECK(err() == SCPI_ERR_ILLEGAL_VALUE && store[UI_ACQ_MODE] == 0);
    q(":MEAS:SOUR CHAN2");
    CHECK(store[UI_MEAS_SOURCE] == 1 && !strcmp(q(":MEAS:SOUR?"), "CHAN2"));
    q(":MEAS:SOUR BOTH");
    CHECK(store[UI_MEAS_SOURCE] == 2 && !strcmp(q(":MEAS:SOUR?"), "BOTH"));
    q(":MEAS:DISP OFF");
    CHECK(store[UI_DISP_READOUTS] == 0 && !strcmp(q(":MEAS:DISP?"), "0"));
    q(":SYST:BEEP ON");
    CHECK(store[UI_SYS_BEEP] == 1 && !strcmp(q(":SYST:BEEP?"), "1"));
    q(":SYST:BEEP");
    CHECK(err() == SCPI_ERR_MISSING_PARAM);

    // retired for OpenOSC's names (one command for one thing)
    q(":MEAS:SPAN REC");
    CHECK(err() == SCPI_ERR_UNDEFINED_HEADER);
    q(":CURS:DISP ON");
    CHECK(err() == SCPI_ERR_UNDEFINED_HEADER);
    q(":DISP:GRID 0");
    CHECK(err() == SCPI_ERR_UNDEFINED_HEADER);
    q(":SYST:DISP:BRIG 7");
    CHECK(err() == SCPI_ERR_UNDEFINED_HEADER);

    // the panel's items: exactly the ones named, in id order in the reply
    q(":MEAS:SHOW VRMS,freq,PDUT");
    CHECK(store[UI_MEAS_RMS] == 1 && store[UI_MEAS_FREQ] == 1 && store[UI_MEAS_DUTY] == 1 && store[UI_MEAS_PKPK] == 0);
    CHECK(!strcmp(q(":MEAS:SHOW?"), "FREQ,VRMS,PDUT"));
    q(":MEAS:SHOW NONE");
    CHECK(!strcmp(q(":MEAS:SHOW?"), "NONE") && store[UI_MEAS_RMS] == 0);
    store[UI_MEAS_COUNTER] = 1;
    sets = 0;
    q(":MEAS:SHOW VPP,BOGUS");  // a bad name changes nothing
    CHECK(err() == SCPI_ERR_ILLEGAL_VALUE && sets == 0 && !strcmp(q(":MEAS:SHOW?"), "COUN"));
    CHECK(err() == 0);

    // <menu>:CONT: index,"name" for a choice, a write by index or ON|OFF, OPT? the names
    store[UI_DISP_GRID] = 1;
    CHECK(!strcmp(q("DISP:CONT? GRID"), "1,\"On\""));
    q("DISP:CONT GRID,0");
    CHECK(err() == 0 && store[UI_DISP_GRID] == 0 && !strcmp(q("DISP:CONT? \"grid\""), "0,\"Off\""));
    q("DISP:CONT TIMECURSORS,ON");
    CHECK(err() == 0 && store[UI_DISP_CURSORS] == 1 && !strcmp(q("DISP:CONT? VOLTAGECURSORS"), "1,\"On\""));
    CHECK(!strcmp(q("DISP:CONT:OPT? GRID"), "2,2,\"Off\",\"On\""));
    CHECK(!strcmp(q("DISP:CONT? PERSISTENCE"), "NAN") && err() == SCPI_ERR_ILLEGAL_VALUE);  // not built here
    q("DISP:CONT GRID,2");
    CHECK(err() == -222 && store[UI_DISP_GRID] == 0);
    q("DISP:CONT GRID,0.5");
    CHECK(err() == -222);
    q("DISP:CONT GRID");
    CHECK(err() == SCPI_ERR_MISSING_PARAM);
    q("DISP:CONT GRID,");
    CHECK(err() == SCPI_ERR_MISSING_PARAM);

    store[UI_CH2_VDIV] = 3;
    CHECK(!strcmp(q("CHAN2:CONT? SCALE"), "3,\"100mV\""));
    q("CHAN2:CONT SCALE, 6");
    CHECK(err() == 0 && store[UI_CH2_VDIV] == 6 && store[UI_CH1_VDIV] == 0);
    refuse_vdiv = true;  // the scope keeps a V/div outside the probe's window
    q("CHAN2:CONT SCALE,9");
    CHECK(err() == -222 && store[UI_CH2_VDIV] == 6);
    refuse_vdiv = false;
    q("CHAN1:CONT COUPLING,1");
    CHECK(err() == 0 && store[UI_CH1_COUPLING] == 1);
    CHECK(!strcmp(q("CHAN1:CONT:OPT? PROBE,2"), "4,2,\"100X\",\"1000X\""));
    CHECK(!strcmp(q("CHAN1:CONT:OPT? PROBE,5"), "NAN") && err() == -222);
    store[UI_CH1_ON] = 1;
    greyed[UI_CH1_ON] = true;  // CH1 is always on
    q("CHAN1:CONT ENABLED,0");
    CHECK(err() == -221 && store[UI_CH1_ON] == 1);
    q("CHAN1:CONT ENABLED,1");  // the value in force: nothing to do
    CHECK(err() == 0);
    q("CHAN3:CONT? SCALE");
    CHECK(err() != 0);
    CHECK(!strcmp(q("ACQ:CONT? TIMEBASE"), "NAN") && err() == SCPI_ERR_ILLEGAL_VALUE);
    q("MEAS:CONT BASIS,1");
    CHECK(err() == 0 && store[UI_MEAS_SPAN] == 1 && !strcmp(q("MEAS:CONT? BASIS"), "1,\"Record\""));
    busy = true;  // Auto Setup or Self calibration: writes refused, reads answer
    q("MEAS:CONT BASIS,0");
    CHECK(err() == -221 && store[UI_MEAS_SPAN] == 1 && !strcmp(q("MEAS:CONT? BASIS"), "1,\"Record\""));
    busy = false;
    CHECK(!strcmp(q("SYST:DMM:CONT? RELATIVE"), "NAN") && err() == SCPI_ERR_UNDEFINED_HEADER);  // the meter's, off its screen

    mode = MODE_METER;
    CHECK(!strcmp(q("DISP:CONT? GRID"), "NAN") && err() == SCPI_ERR_UNDEFINED_HEADER);  // the scope's, off its screen
    CHECK(!strcmp(q("SYST:DMM:CONT? RELATIVE"), "0,\"Off\""));
    q("SYST:DMM:CONT RELATIVE,1");
    CHECK(err() == -221 && !rel);  // nothing to be relative to
    have_reading = true;
    q("SYST:DMM:CONT RELATIVE,ON");
    CHECK(err() == 0 && rel);
    CHECK(!strcmp(q("SYST:DMM:CONT? RESETSTATISTICS"), "ACTION"));
    q("SYST:DMM:CONT RESETSTATISTICS");
    CHECK(err() == 0 && stats_cleared == 1);
    q("SYST:DMM:CONT RESETSTATISTICS,1");
    CHECK(err() == SCPI_ERR_PARAM_NOT_ALLOWED && stats_cleared == 1);
    CHECK(!strcmp(q("SYST:DMM:CONT:OPT? RESETSTATISTICS"), "NAN") && err() == -221);
    // the meter log: LOGSTART starts and stops it, LOGINTERVAL the next one's interval
    CHECK(!strcmp(q("SYST:DMM:CONT? LOGSTART"), "ACTION"));
    q("SYST:DMM:CONT LOGSTART");
    CHECK(err() == 0 && logging && log_starts == 1);
    q("SYST:DMM:CONT LOGSTART");
    CHECK(err() == 0 && !logging);
    no_chip = true;
    q("SYST:DMM:CONT LOGSTART");
    CHECK(err() == -221 && !logging);
    no_chip = false;
    CHECK(!strcmp(q("SYST:DMM:CONT? LOGINTERVAL"), "0,\"1 s\""));
    q("SYST:DMM:CONT LOGINTERVAL,5");
    CHECK(err() == 0 && log_interval == 5 && !strcmp(q("SYST:DMM:CONT? LOGINTERVAL"), "5,\"1 min\""));
    q("SYST:DMM:CONT LOGINTERVAL,9");
    CHECK(err() == -222 && log_interval == 5);
    CHECK(!strncmp(q("SYST:DMM:CONT:OPT? LOGINTERVAL"), "9,9,\"1 s\",", 10));
    // the voltage warning (OpenOSC #327): a toggle, two numbers in whole volts 10-250, a colour
    CHECK(!strcmp(q("SYST:DMM:CONT? WARNING"), "1,\"On\""));
    q("SYST:DMM:CONT WARNING,OFF");
    CHECK(err() == 0 && !hv_on);
    CHECK(!strcmp(q("SYST:DMM:CONT? WARNDC"), "60") && !strcmp(q("SYST:DMM:CONT? warnac"), "30"));
    q("SYST:DMM:CONT WARNDC,48");
    CHECK(err() == 0 && hv_v[0] == 48);
    q("SYST:DMM:CONT WARNAC,251");
    CHECK(err() == -222 && hv_v[1] == 30);
    q("SYST:DMM:CONT WARNAC,9");
    CHECK(err() == -222 && hv_v[1] == 30);
    q("SYST:DMM:CONT WARNAC,33.5");
    CHECK(err() == -222 && hv_v[1] == 30);
    CHECK(!strcmp(q("SYST:DMM:CONT:OPT? WARNDC"), "NAN") && err() == -221);  // a number has no options
    q("SYST:DMM:CONT WARNCOLOR,3");
    CHECK(err() == 0 && hv_col == 3 && !strcmp(q("SYST:DMM:CONT? WARNCOLOR"), "3,\"Pink\""));
    CHECK(!strncmp(q("SYST:DMM:CONT:OPT? WARNCOLOR"), "8,8,\"Red\",", 10));
    q("SYST:DMM:CONT WARNCOLOR,8");
    CHECK(err() == -222 && hv_col == 3);
    CHECK(!strcmp(q("SYST:DMM:CONT? DBM"), "0,\"Off\""));  // off by default; plain ohms, no UI glyph
    q("SYST:DMM:CONT DBM,2");
    CHECK(err() == 0 && dbm_ref == 2 && !strcmp(q("SYST:DMM:CONT? DBM"), "2,\"600\""));
    CHECK(!strcmp(q("SYST:DMM:CONT:OPT? DBM"), "3,3,\"Off\",\"50\",\"600\""));
    q("SYST:DMM:CONT DBM,3");
    CHECK(err() == -222 && dbm_ref == 2);
    CHECK(!strcmp(q("SYST:DMM:CONT? DIODEBEEP"), "0,\"Off\""));  // off by default
    q("SYST:DMM:CONT DIODEBEEP,ON");
    CHECK(err() == 0 && diode_beep && !strcmp(q("SYST:DMM:CONT? DIODEBEEP"), "1,\"On\""));
    q("SYST:DMM:CONT DIODEBEEP,0");
    CHECK(err() == 0 && !diode_beep);
    q("SYST:DMM:CONT DIODEBEEP,2");
    CHECK(err() == -222 && !diode_beep);
    q("ANAL:ACT RESETPAN");
    CHECK(err() == SCPI_ERR_UNDEFINED_HEADER && acts == 0);
    mode = MODE_SCOPE;

    // ANAL:ACT
    q("ANAL:ACT TRIGGERMIDPOINT");
    CHECK(err() == 0 && acts == 1 && last_act == SCOPE_UI_LEVEL50);
    q("ANALyze:ACTion centerchannels");
    CHECK(err() == 0 && last_act == SCOPE_UI_CENTER);
    q("ANAL:ACT ARMSINGLE");
    CHECK(err() == 0 && last_act == SCOPE_UI_SINGLE);
    refuse_act = true;
    q("ANAL:ACT RESETPAN");
    CHECK(err() == -221 && last_act == SCOPE_UI_RESET_PAN);
    refuse_act = false;
    q("ANAL:ACT SAVECSV");
    CHECK(err() == -241 && acts == 4);
    q("ANAL:ACT SIDEWAYS");
    CHECK(err() == SCPI_ERR_ILLEGAL_VALUE);
    busy = true;
    q("ANAL:ACT RESETPAN");
    CHECK(err() == -221 && acts == 4);
    busy = false;
    CHECK(err() == 0);

    printf("menu_scpi: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
