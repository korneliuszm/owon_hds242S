// menu_scpi.c: menu rows over SCPI (OpenOSC's <menu>:CONT, ANAL:ACT and our own commands), against a fake menu store
#include <stdio.h>
#include <string.h>

#include "gen.h"
#include "menu_scpi.h"
#include "meter.h"
#include "meteralarm.h"
#include "meterclamp.h"
#include "meterloop.h"
#include "modes.h"
#include "scope.h"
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
const char *const ui_avg_names[] = {"2x", "4x", "8x", "16x", "32x", 0};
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
// meter_ui.c's loop rows, as its op_get/op_set make them
static struct meterloop loop = METERLOOP_DEFAULT;
static struct meteralarm alarm_cfg;
static bool clamp_on;
static int32_t clamp_factor = METERCLAMP_DEFAULT;
int32_t meter_ui_setting(uint16_t id) {
    switch (id) {
    case UI_METER_ALARM: return alarm_cfg.mode;
    case UI_METER_ALARM_UNIT: return alarm_cfg.unit;
    case UI_METER_ALARM_HIGH: return alarm_cfg.high;
    case UI_METER_ALARM_LOW: return alarm_cfg.low;
    case UI_METER_CLAMP: return clamp_on;
    case UI_METER_CLAMP_PRESET: return meterclamp_preset(clamp_factor);
    case UI_METER_CLAMP_FACTOR: return clamp_factor;
    case UI_METER_LOOP_PRESET: return meterloop_preset(&loop);
    case UI_METER_LOOP_LOW: return loop.low;
    case UI_METER_LOOP_HIGH: return loop.high;
    case UI_METER_LOOP_UNIT: return loop.unit;
    case UI_METER_LOOP_RES: return !!(loop.flags & METERLOOP_F_WHOLE);
    case UI_METER_LOOP_NAMUR: return !!(loop.flags & METERLOOP_F_NAMUR);
    default: return 0;
    }
}
void meter_ui_set_setting(uint16_t id, int32_t v) {
    switch (id) {
    case UI_METER_ALARM: alarm_cfg.mode = (uint8_t)v; break;
    case UI_METER_ALARM_UNIT: alarm_cfg.unit = (uint8_t)v; break;
    case UI_METER_ALARM_HIGH: alarm_cfg.high = v; break;
    case UI_METER_ALARM_LOW: alarm_cfg.low = v; break;
    case UI_METER_CLAMP: clamp_on = v; break;
    case UI_METER_CLAMP_PRESET: clamp_factor = meterclamp_preset_factor((int)v); break;
    case UI_METER_CLAMP_FACTOR: clamp_factor = v; break;
    case UI_METER_LOOP_PRESET: meterloop_set_preset(&loop, (int)v); break;
    case UI_METER_LOOP_LOW: loop.low = meterloop_align(&loop, v); break;
    case UI_METER_LOOP_HIGH: loop.high = meterloop_align(&loop, v); break;
    case UI_METER_LOOP_UNIT: loop.unit = (uint8_t)v; break;
    case UI_METER_LOOP_RES: meterloop_set_whole(&loop, v != 0); break;
    case UI_METER_LOOP_NAMUR: loop.flags = (uint8_t)(v ? loop.flags | METERLOOP_F_NAMUR : loop.flags & ~METERLOOP_F_NAMUR); break;
    case UI_METER_LOOP_RESET: loop = (struct meterloop)METERLOOP_DEFAULT; break;
    default: break;
    }
}

static int32_t store[256];
static bool greyed[256];
static int sets, acts, last_act, stats_cleared;
static bool busy, refuse_act, have_reading, rel;
static enum app_mode mode = MODE_SCOPE;
int32_t scope_ui_setting(uint16_t id) { return store[id & 0xFF]; }
static bool refuse_vdiv, stock_gw = true;  // stock's gateware: Mode's Hi-res is refused (scope.c scope_set_acq)
void scope_ui_set_setting(uint16_t id, int32_t v) {
    if (refuse_vdiv && id == UI_CH2_VDIV) return;
    if (stock_gw && id == UI_ACQ_MODE && v >= 2) return;
    if (stock_gw && (id == UI_TB_FINE || id == UI_CH1_FINE || id == UI_CH2_FINE) && v) return;  // Fine: our gateware only
    store[id & 0xFF] = v;
    sets++;
}
bool scope_can_average(void) { return !stock_gw; }

// trigout.c's neighbours: the registers it last wrote, the generator's output and Gen Out lent to the pulse
static bool gen_on;
void log_printf(const char *fmt, ...) { (void)fmt; }
static int lent;
static uint16_t out_mode, out_width;
bool scope_can_trgout(void) { return !stock_gw; }
void scope_trgout(uint16_t mode, uint16_t width) { out_mode = mode, out_width = width; }
void scope_trigger(struct scope_trigger *t) { memset(t, 0, sizeof *t); }
bool scope_set_source_gen(void) { return true; }
bool gen_can_lend(void) { return true; }
bool gen_ramping(void) { return false; }
void gen_wait(void) {}
void gen_output(bool o) { gen_on = o; }
int gen_lent(void) { return lent; }
bool gen_lend(int mv) { return mv && gen_on ? false : (lent = mv, true); }
bool gen_is_on(void) { return gen_on; }
bool gen_present(void) { return true; }
enum gen_shape gen_shape_now(void) { return GEN_SINE; }

// Segments, as scope.c keeps them: 5 held and the last shown once stopped
static struct scope_segs segs;
static bool segs_on, segs_run;
static unsigned segs_i;
bool scope_can_segments(void) { return !stock_gw; }
bool scope_segments_on(void) { return segs_on; }
bool scope_set_segments(bool on) {
    if (on && stock_gw) return false;
    segs_on = on;
    return true;
}
unsigned scope_segments_value(unsigned i) { return i < SCOPE_SEGS ? (const uint8_t[]){2, 5, 10, 25, 50, 100, 200}[i] : 0; }
unsigned scope_segments(void) { return segs_i; }
bool scope_set_segments_n(unsigned i) { return segs_i = i, true; }
void scope_segs(struct scope_segs *s) { *s = segs; }
bool scope_segment_show(unsigned i, bool all) {
    if (segs_run) return false;
    segs.shown = (uint8_t)i;
    segs.all = all;
    return true;
}
bool scope_segment_time(unsigned i, int64_t *t64) {
    *t64 = i == 5 ? 2000000LL * 64000000000 + 63999999999 : (int64_t)(i - 1) * 33;
    return true;
}
bool scope_ui_setting_enabled(uint16_t id) { return !greyed[id & 0xFF]; }
static int row_runs;
static uint16_t last_row;
void scope_ui_run_row(uint16_t id) { row_runs++, last_row = id; }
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
    q(":XY:FREQ 50"), q(":XY:RES 2000");
    CHECK(!strcmp(q(":XY:FREQ?"), "50") && !strcmp(q(":XY:RES?"), "2000"));  // words of digits, once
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
    sets = 0;
    q(":TIM:REF LEFT");
    CHECK(store[UI_TB_TREF] == 0 && sets == 1 && !strcmp(q(":TIM:REF?"), "LEFT"));
    q(":TIMebase:REFerence right");
    CHECK(store[UI_TB_TREF] == 2 && !strcmp(q(":TIM:REF?"), "RIGH"));
    q(":TIM:REF CENT");
    CHECK(store[UI_TB_TREF] == 1 && !strcmp(q(":TIM:REF?"), "CENT"));
    q(":TIM:REF 10");
    CHECK(err() == SCPI_ERR_ILLEGAL_VALUE && store[UI_TB_TREF] == 1);
    q(":ACQ:TYPE PEAK");
    CHECK(store[UI_ACQ_MODE] == 1 && !strcmp(q(":ACQ:TYPE?"), "PEAK"));
    q(":ACQuire:TYPE normal");
    CHECK(store[UI_ACQ_MODE] == 0 && !strcmp(q(":ACQ:TYPE?"), "NORM"));
    q(":ACQ:TYPE AVER");  // averaging, high resolution: our gateware only
    CHECK(err() == -241 && store[UI_ACQ_MODE] == 0);
    q(":ACQ:TYPE HRES");
    CHECK(err() == -241 && store[UI_ACQ_MODE] == 0);
    q(":ACQ:COUN 8");
    CHECK(err() == -241);
    q(":ACQ:COUN?");
    CHECK(err() == -241);
    static const char *const none[] = {":ACQ:MODE SEGM", ":ACQ:SEGM:COUN 5", ":ACQ:SEGM:COUN?", ":ACQ:SEGM:IND 1",
                                       ":ACQ:SEGM:ANAL", ":WAV:SEGM:COUN?", ":WAV:SEGM:TTAG?", ":TRIG:OUTP COMP", ":TRIG:OUTP:SIGN?",
                                       ":TRIG:OUTP:WIDT 1us", ":TRIG:OUTP:LEV?", ":TRIG:OUTP:POL POS"};
    for (unsigned i = 0; i < sizeof none / sizeof none[0]; i++) {
        q(none[i]);
        CHECK(err() == -241);
    }
    q(":TIM:VERN ON");
    CHECK(err() == -241 && store[UI_TB_FINE] == 0 && !strcmp(q(":TIM:VERN?"), "0"));
    q(":TIM:VERN OFF");
    CHECK(err() == 0);
    q(":CHAN1:VERN ON");
    CHECK(err() == -241 && store[UI_CH1_FINE] == 0 && !strcmp(q(":CHAN1:VERN?"), "0"));
    q(":CHAN2:VERN OFF");
    CHECK(err() == 0);
    stock_gw = false;
    q(":CHANnel2:VERNier 1");
    CHECK(err() == 0 && store[UI_CH2_FINE] == 1 && store[UI_CH1_FINE] == 0 && !strcmp(q(":CHAN2:VERN?"), "1") && !strcmp(q(":CHAN1:VERN?"), "0"));
    q(":CHAN:VERN ON");  // no number: CHANnel1, as SCPI's default suffix
    CHECK(err() == 0 && store[UI_CH1_FINE] == 1);
    q(":CHAN3:VERN ON");
    CHECK(err() == -224);
    q(":CHAN1:VERN");
    CHECK(err() == -109);
    q(":CHAN1:VERN 2.1");
    CHECK(err() == -224);
    q(":CHAN1:VERN OFF");
    q(":CHAN2:VERN 0");
    CHECK(err() == 0 && store[UI_CH1_FINE] == 0 && store[UI_CH2_FINE] == 0);
    q(":TIMebase:VERNier 1");
    CHECK(err() == 0 && store[UI_TB_FINE] == 1 && !strcmp(q(":TIM:VERN?"), "1"));
    q(":TIM:VERN OFF");
    CHECK(err() == 0 && store[UI_TB_FINE] == 0);
    q(":ACQ:TYPE HRESolution");
    CHECK(err() == 0 && store[UI_ACQ_MODE] == 2 && !strcmp(q(":ACQ:TYPE?"), "HRES"));
    q(":ACQ:TYPE AVERage");
    CHECK(err() == 0 && store[UI_ACQ_MODE] == 3 && !strcmp(q(":ACQ:TYPE?"), "AVER"));
    for (int i = 0; i < 5; i++) {  // 2 to 32: only these
        char line[24], want[8];
        snprintf(line, sizeof line, ":ACQ:COUNt %d", 2 << i);
        snprintf(want, sizeof want, "%d", 2 << i);
        q(line);
        CHECK(err() == 0 && store[UI_ACQ_AVG] == i && !strcmp(q(":ACQ:COUN?"), want));
    }
    static const char *const wrong[] = {":ACQ:COUN 1", ":ACQ:COUN 3", ":ACQ:COUN 64", ":ACQ:COUN 0", ":ACQ:COUN -2"};
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        q(wrong[i]);
        CHECK(err() == -222 && store[UI_ACQ_AVG] == 4);
    }
    q(":ACQ:COUN");
    CHECK(err() == SCPI_ERR_MISSING_PARAM);
    // Trigger out
    CHECK(!strcmp(q(":TRIG:OUTP?"), "OFF") && !strcmp(q(":TRIG:OUTP:SIGN?"), "TRIG") && !strcmp(q(":TRIG:OUTP:POL?"), "POS"));
    CHECK(!strcmp(q(":TRIG:OUTP:WIDT?"), "5.000000e-06") && !strcmp(q(":TRIG:OUTP:LEV?"), "3.300e+00"));
    q(":TRIGger:OUTPut COMP");
    q(":TRIG:OUTP:SIGN WAVEgen");
    q(":TRIG:OUTP:POL NEG");
    q(":TRIG:OUTP:WIDT 5us");
    CHECK(err() == 0 && out_mode == 6 && out_width == 625 && !strcmp(q(":TRIG:OUTP?"), "COMP"));
    CHECK(!strcmp(q(":TRIG:OUTP:SIGN?"), "WAVE") && !strcmp(q(":TRIG:OUTP:POL?"), "NEG"));
    q(":TRIG:OUTP:WIDT 0.6ms");
    CHECK(err() == -222 && out_width == 625);
    q(":TRIG:OUTP:LEV 2.5");
    CHECK(err() == 0 && !strcmp(q(":TRIG:OUTP:LEV?"), "2.500e+00"));
    q(":TRIG:OUTP:LEV 5");
    CHECK(err() == -222);
    gen_on = true;
    q(":TRIG:OUTP GEN");
    CHECK(err() == -221 && !lent && !strcmp(q(":TRIG:OUTP?"), "COMP"));
    gen_on = false;
    q(":TRIG:OUTP GEN");
    CHECK(err() == 0 && lent == 2500 && (out_mode & 3) == 0);
    gen_on = true;  // the pulse
    q(":TRIG:OUTP:LEV 1.8");
    CHECK(err() == -221);
    q(":TRIG:OUTP OFF");
    CHECK(err() == 0 && !lent && out_mode == 0);
    q(":TRIG:OUTP BOTH");
    CHECK(err() == SCPI_ERR_ILLEGAL_VALUE);
    gen_on = false;
    // Segments
    CHECK(!strcmp(q(":ACQ:MODE?"), "RTIM"));
    q(":ACQuire:MODE SEGMented");
    CHECK(err() == 0 && segs_on && !strcmp(q(":ACQ:MODE?"), "SEGM"));
    q(":ACQ:MODE ETIM");
    CHECK(err() == SCPI_ERR_ILLEGAL_VALUE && segs_on);
    q(":ACQ:SEGM:COUN 200");
    CHECK(err() == 0 && segs_i == 6 && !strcmp(q(":ACQ:SEGM:COUN?"), "200"));
    q(":ACQ:SEGM:COUN 7");
    CHECK(err() == -222 && segs_i == 6);
    segs = (struct scope_segs){.n = 10, .held = 5};  // running
    segs_run = true;
    CHECK(!strcmp(q(":WAV:SEGM:COUN?"), "5") && !strcmp(q(":ACQ:SEGM:IND?"), "5"));
    q(":ACQ:SEGM:IND 2");
    CHECK(err() == -221);
    q(":ACQ:SEGM:ANAL");
    CHECK(err() == -221);
    q(":WAV:SEGM:TTAG?");
    CHECK(err() == -221);
    segs_run = false;
    segs.shown = 5;
    CHECK(!strcmp(q(":WAV:SEGM:TTAG?"), "2000000.999999999984"));
    q(":ACQ:SEGM:ANAL");
    CHECK(err() == 0 && segs.all && segs.shown == 5);
    q(":ACQ:SEGM:IND 2");
    CHECK(err() == 0 && !segs.all && segs.shown == 2 && !strcmp(q(":WAV:SEGM:TTAG?"), "0.000000000515"));
    q(":ACQ:SEGM:IND 6");
    CHECK(err() == -222 && segs.shown == 2);
    q(":ACQ:SEGM:IND 0");
    CHECK(err() == -222);
    q(":ACQ:MODE RTIM");
    CHECK(err() == 0 && !segs_on);
    q(":ACQ:TYPE NORM");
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
    CHECK(!strcmp(q("DISP:CONT? GLOW"), "NAN") && err() == SCPI_ERR_ILLEGAL_VALUE);  // not built here
    // Persistence, and the action that clears what has added up; both greyed under stock's gateware
    CHECK(!strcmp(q("DISP:CONT:OPT? PERSISTENCE"), "2,2,\"Off\",\"Infinite\""));
    q("DISP:CONT PERSISTENCE,1");
    CHECK(err() == 0 && store[UI_DISP_PERSIST & 0xFF] == 1 && !strcmp(q("DISP:CONT? PERSISTENCE"), "1,\"Infinite\""));
    q("DISP:CONT PERSISTENCE,6");  // OpenOSC's Infinite: off this list
    CHECK(err() == -222 && store[UI_DISP_PERSIST & 0xFF] == 1);
    q("DISP:CONT CLEAR");
    CHECK(err() == 0 && row_runs == 1 && last_row == UI_DISP_CLEAR && !strcmp(q("DISP:CONT? CLEAR"), "ACTION"));
    q("DISP:CONT CLEAR,1");
    CHECK(err() == SCPI_ERR_PARAM_NOT_ALLOWED && row_runs == 1);
    // Interpolation in OpenOSC's order, without its Spline
    CHECK(!strcmp(q("DISP:CONT:OPT? INTERPOLATION"), "2,2,\"Linear\",\"Sinc\""));
    q("DISP:CONT INTERPOLATION,1");
    CHECK(err() == 0 && store[UI_DISP_INTERP & 0xFF] == 1 && !strcmp(q("DISP:CONT? INTERPOLATION"), "1,\"Sinc\""));
    q("DISP:CONT INTERPOLATION,2");
    CHECK(err() == -222 && store[UI_DISP_INTERP & 0xFF] == 1);
    q("DISP:CONT INTERPOLATION,0");
    CHECK(err() == 0 && store[UI_DISP_INTERP & 0xFF] == 0 && !strcmp(q("DISP:CONT? INTERPOLATION"), "0,\"Linear\""));
    greyed[UI_DISP_INTERP & 0xFF] = true;
    q("DISP:CONT INTERPOLATION,1");
    CHECK(err() == -221 && store[UI_DISP_INTERP & 0xFF] == 0 && !strcmp(q("DISP:CONT? INTERPOLATION"), "0,\"Linear\""));
    q("DISP:CONT THINTRACE,ON");
    CHECK(err() == 0 && store[UI_DISP_THIN & 0xFF] == 1 && !strcmp(q("DISP:CONT? THINTRACE"), "1,\"On\""));
    greyed[UI_DISP_THIN & 0xFF] = true;
    q("DISP:CONT THINTRACE,0");
    CHECK(err() == -221 && store[UI_DISP_THIN & 0xFF] == 1);
    greyed[UI_DISP_PERSIST & 0xFF] = greyed[UI_DISP_CLEAR & 0xFF] = true;
    store[UI_DISP_PERSIST & 0xFF] = 0;
    q("DISP:CONT PERSISTENCE,1");
    CHECK(err() == -221 && store[UI_DISP_PERSIST & 0xFF] == 0);
    q("DISP:CONT CLEAR");
    CHECK(err() == -221 && row_runs == 1 && stats_cleared == 0);
    q("DISP:CONT GRID,2");
    CHECK(err() == -222 && store[UI_DISP_GRID] == 0);
    q("DISP:CONT GRID,0.5");
    CHECK(err() == -222);
    q("DISP:CONT GRID");
    CHECK(err() == SCPI_ERR_MISSING_PARAM);
    q("DISP:CONT GRID,");
    CHECK(err() == SCPI_ERR_MISSING_PARAM);

    // The panel's view shift: none (500 of 1000), and nothing to set; the panel reads it as parseFloat, (500 - v) x 8 / 1000 div
    sets = 0;
    CHECK(!strcmp(q("DISP:CONT? POSITION1"), "500") && !strcmp(q("DISP:CONT? position2"), "500") && err() == 0);
    q("DISP:CONT POSITION1,500");
    CHECK(err() == 0);
    q("DISP:CONT POSITION2,501");
    CHECK(err() == -222);
    q("DISP:CONT POSITION1,ON");
    CHECK(err() == -222);
    CHECK(!strcmp(q("DISP:CONT:OPT? POSITION1"), "NAN") && err() == -221);  // a number has no choices
    CHECK(!strcmp(q("DISP:CONT? POSITION"), "NAN") && err() == SCPI_ERR_ILLEGAL_VALUE);
    CHECK(!strcmp(q("DISP:CONT? POSITION3"), "NAN") && err() == SCPI_ERR_ILLEGAL_VALUE);
    CHECK(sets == 0 && hv_v[0] == 60 && hv_v[1] == 30);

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
    // the 4-20 mA loop (OpenOSC b8a6df53): the ends in tenths, presets and units by OpenOSC's names
    CHECK(!strcmp(q("SYST:DMM:CONT? LOOPPRESET"), "1,\"0..100%\"") && !strcmp(q("SYST:DMM:CONT? LOOPHIGH"), "1000"));
    q("SYST:DMM:CONT LOOPPRESET,5");
    CHECK(err() == 0 && loop.low == 320 && loop.high == 2120 && !strcmp(q("SYST:DMM:CONT? LOOPUNIT"), "2,\"\xC2\xB0" "F\""));
    CHECK(!strcmp(q("SYST:DMM:CONT? LOOPPRESET"), "5,\"32..212 \xC2\xB0" "F\""));
    CHECK(!strncmp(q("SYST:DMM:CONT:OPT? LOOPPRESET"), "12,12,\"Custom\",\"0..100%\",\"0..60 Hz\",", 36));
    q("SYST:DMM:CONT LOOPLOW,-1000001");
    CHECK(err() == -222 && loop.low == 320);
    q("SYST:DMM:CONT LOOPLOW,-15");
    CHECK(err() == 0 && loop.low == -15 && !strcmp(q("SYST:DMM:CONT? LOOPPRESET"), "0,\"Custom\""));
    q("SYST:DMM:CONT LOOPRES,1");  // whole units round the ends
    CHECK(err() == 0 && loop.low == -20 && !strcmp(q("SYST:DMM:CONT? LOOPRES"), "1,\"1\""));
    q("SYST:DMM:CONT LOOPHIGH,1234");
    CHECK(err() == 0 && loop.high == 1230);
    q("SYST:DMM:CONT LOOPNAMUR,ON");
    CHECK(err() == 0 && (loop.flags & METERLOOP_F_NAMUR));
    q("SYST:DMM:CONT LOOPUNIT,16");
    CHECK(err() == -222 && loop.unit == 2);
    CHECK(!strcmp(q("SYST:DMM:CONT? LOOPRESET"), "ACTION"));
    q("SYST:DMM:CONT LOOPRESET");
    CHECK(err() == 0 && loop.low == 0 && loop.high == 1000 && loop.flags == 0 && loop.unit == 0);
    // the current clamp, ours: the factor in hundredths of a mV/A
    CHECK(!strcmp(q("SYST:DMM:CONT? CLAMP"), "0,\"Off\"") && !strcmp(q("SYST:DMM:CONT? CLAMPFACTOR"), "1000"));
    q("SYST:DMM:CONT CLAMP,ON");
    CHECK(err() == 0 && clamp_on && !strcmp(q("SYST:DMM:CONT? CLAMP"), "1,\"On\""));
    CHECK(!strcmp(q("SYST:DMM:CONT:OPT? CLAMPPRESET"), "4,4,\"Custom\",\"1mV/A\",\"10mV/A\",\"100mV/A\""));
    q("SYST:DMM:CONT CLAMPPRESET,3");
    CHECK(err() == 0 && clamp_factor == 10000 && !strcmp(q("SYST:DMM:CONT? CLAMPFACTOR"), "10000"));
    q("SYST:DMM:CONT CLAMPFACTOR,6670");
    CHECK(err() == 0 && clamp_factor == 6670 && !strcmp(q("SYST:DMM:CONT? CLAMPPRESET"), "0,\"Custom\""));
    q("SYST:DMM:CONT CLAMPFACTOR,9");
    CHECK(err() == -222 && clamp_factor == 6670);
    q("SYST:DMM:CONT CLAMPFACTOR,1000001");
    CHECK(err() == -222 && clamp_factor == 6670);
    // the limit alarm, ours: limits in thousandths of its unit
    CHECK(!strcmp(q("SYST:DMM:CONT? ALARM"), "0,\"Off\"") && !strcmp(q("SYST:DMM:CONT? ALARMHIGH"), "0"));
    CHECK(!strcmp(q("SYST:DMM:CONT:OPT? ALARM"), "4,4,\"Off\",\"Above\",\"Below\",\"Outside\""));
    CHECK(!strncmp(q("SYST:DMM:CONT:OPT? ALARMUNIT"), "12,12,\"V\",\"mV\",\"A\",\"mA\",\"Ohm\",\"kOhm\",", 37));
    q("SYST:DMM:CONT ALARMUNIT,5");
    q("SYST:DMM:CONT ALARMHIGH,99999999");
    q("SYST:DMM:CONT ALARMLOW,-4700");
    q("SYST:DMM:CONT ALARM,3");
    CHECK(err() == 0 && alarm_cfg.mode == 3 && alarm_cfg.unit == 5 && alarm_cfg.high == 99999999 && alarm_cfg.low == -4700);
    CHECK(!strcmp(q("SYST:DMM:CONT? ALARMLOW"), "-4700") && !strcmp(q("SYST:DMM:CONT? ALARMUNIT"), "5,\"kOhm\""));
    q("SYST:DMM:CONT ALARMHIGH,100000000");
    CHECK(err() == -222 && alarm_cfg.high == 99999999);
    q("SYST:DMM:CONT ALARM,4");
    CHECK(err() == -222 && alarm_cfg.mode == 3);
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
