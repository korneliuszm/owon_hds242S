// U15 frame decoding, the meter's number formats and its hold/relative/statistics session. Pure C, no
// hardware: host-tested (tests/test_meter.c). Evidence: Tools-Bench hds25s/docs/protocol.md, stock routines cited.
#ifndef METERFMT_H
#define METERFMT_H

#include <stdbool.h>
#include <stdint.h>

#define METER_FRAME_LEN 9  // bytes 1-9 of a frame, between "66 20" and CR LF

enum meter_func {
    METER_DCV, METER_ACV, METER_DCMV, METER_ACMV, METER_OHM, METER_CONT, METER_DIODE, METER_CAP,
    METER_DCA, METER_ACA, METER_DCMA, METER_ACMA,  // current: never without allow_current
    METER_FREQ,                                    // AC V read as frequency (U15 command 05, meter.h)
    METER_FUNC_COUNT,                              // also "not known"
};

// In the meter log only: a current clamp's amperes (meterclamp.h). The top codes a row's five bits hold; versions up to
// 0.21.1 write their unit and function as "?"
#define METER_LOG_CLAMP_DC 30U
#define METER_LOG_CLAMP_AC 31U

enum meter_base { BASE_V, BASE_A, BASE_OHM, BASE_F, BASE_HZ };

struct meter_decoded {
    uint8_t fn, range;        // byte 1 high and low nibble
    uint16_t count;           // bytes 2-3, big-endian; 0xFFFF = OL
    uint8_t decimals;         // digits after the point: count / 10^decimals (byte 4 bits 3-5, else 1)
    bool ol, negative, ac, autorange;
    bool freq;                // byte 5 bit 2 in volts: U15 shows the frequency, count and prefix bits as for ohms
    bool chip_flag;           // byte 7 bit 6: U15's own relative mode is on (stock's flag 2000194C+0x29, set from
                              // this bit, cleared by command 02): the shown value is a delta, so not a reading
    bool valid;               // function and unit known, and chip_flag clear: usable as a reading
    enum meter_func func;     // what the frame says U15 measures, METER_FUNC_COUNT if unknown
    const char *unit;         // screen unit in the LCD font: "V", "mV", "OHM", "kOHM", "nF", ... or "?"
    double scale;             // unit -> base unit (1e3 for kOHM)
    double value;             // base units (V, A, ohm, F); 0 when OL
    const char *range_label;  // stock's :DMM:RANGE? text (UTF-8 ohm sign), " " in diode and continuity
    char text[12];            // the number as U15 sends it, e.g. "-2.948", or "OL"
};

void meterfmt_decode(const uint8_t raw[METER_FRAME_LEN], struct meter_decoded *d);
uint8_t meterfmt_frame_sub(const uint8_t *raw);  // 0 DC/Ω, 1 AC/continuity, 2 diode; frequency frames count as AC
bool meterfmt_frame_is_freq(const uint8_t *raw);  // function 3 (volts) with byte 5 bit 2
enum meter_func meterfmt_frame_func(const uint8_t *raw);
uint8_t meterfmt_func_fn(enum meter_func f);     // byte 1 high nibble U15 sends in f
uint8_t meterfmt_func_sub(enum meter_func f);
const char *meterfmt_func_name(enum meter_func f);
enum meter_base meterfmt_func_base(enum meter_func f);
bool meterfmt_is_current(enum meter_func f);
// The voltage warning (the screen's high-voltage mark; OpenOSC #327's rule): a live V reading whose magnitude reaches
// the threshold, or OL in V or mV (the voltage unknown), never in the diode test; it clears below 95 % of it. A frame without a
// reading (a range change, or one U15 flags) keeps WAS; another function, AC Hz included, clears it. OpenOSC also warns while the meter
// chip holds or is relative: ours never asks U15 for either (HOLD and REL are the MCU's). Defaults 30 V AC RMS (handheld meters' convention,
// IEC 61010's 33 V) and 60 V DC, both OpenOSC's (owner, 2026-12-06; 48 V DC from 2026-12-04); thresholds 10-250 V as OpenOSC's.
#define METER_HV_AC 30U
#define METER_HV_DC 60U
#define METER_HV_MIN 10U
#define METER_HV_MAX 250U
#define METER_HV_COLOURS 8U  // the reading's colour while warning: red (the default), six more, white (ui_warn_colours)
bool meterfmt_hazard(const struct meter_decoded *d, bool was, unsigned dc_v, unsigned ac_v);
// The warning over successive frames (OpenOSC's VoltageWarningState): the 95 % hold-on only in the same function and
// while the threshold stays or is lowered; after a raise the new one applies at the next reading. Zero it to start.
struct meterfmt_hv {
    bool on;
    uint8_t func;      // enum meter_func of the last frame, METER_FUNC_COUNT + 1 before any
    uint16_t volts;    // the threshold in force
};
bool meterfmt_hv_update(struct meterfmt_hv *h, const struct meter_decoded *d, unsigned dc_v, unsigned ac_v);
// F1-F4 (KEY 0-3) pressed while TARGET is selected, OpenOSC's groups: F1 volts (DC, AC, Hz with FREQ), F2 resistance,
// continuity, diode, capacitance, F3 amps (DC, AC), F4 mV, or mA from a current function. Only F3 and F4 from current
// reach a current function: each a deliberate key (AGENTS.md).
enum meter_func meterfmt_f_key(int key, enum meter_func target, bool freq);
bool meterfmt_has_ranges(enum meter_func f);  // a range to choose: RANG means something (not diode, beep, A;
                                               // nor capacitance: U15 ignores 0x03 there, HDS242S 2026-12-30)
// The jack a current function reads through, for the screen: "A jack" (A) or "mA jack" (mA); NULL for the others,
// which use the V and COM jacks (OpenOSC's jack hint, #41). The words are not checked against the case's marking.
const char *meterfmt_jack(enum meter_func f);

// Range labels: the function's table as stock's :DMM:RANGE? has it (index = range nibble), NULL past the end
const char *meterfmt_range_label(enum meter_func f, uint8_t range);
// The range above or below RANGE in F's table; mV isn't volts' lowest: it is a function of its own
#define METER_RANGE_END (-1)   // none that way
#define METER_RANGE_NONE (-2)  // no ranges to choose in F
int meterfmt_range_next(enum meter_func f, uint8_t range, bool up);
void meterfmt_lcd_label(const char *label, char *out, int cap);  // UTF-8 ohm sign -> "OHM"

// Number text without printf: fixed decimals ("-2.948"), and 4 significant digits with an SI prefix
void meterfmt_fixed(char *out, int cap, double v, int decimals);
void meterfmt_eng(char *out, int cap, double v, enum meter_base base);  // "1.234kOHM", "-20.00mV": no space, as the screens

// dBm of an AC voltage reading across OHMS (OpenOSC d733ac4, its #392): 10 log10(V^2 / (R x 1 mW)), taken as
// 20 log10(V) less the reference's level. Only a positive reading in AC V or AC mV (VOLTS in volts); false for anything
// else (DC, current, AC Hz, zero, OL as 0) or OHMS 0. Float, no libm.
bool meterfmt_dbm(enum meter_func f, double volts, unsigned ohms, float *dbm);
// Settings > Meter > dBm: 0 off (the default), then the reference in ohms (OpenOSC has only 50, always on)
#define METER_DBM_REFS 3U
static inline unsigned meterfmt_dbm_ohms(unsigned ref) { return ref == 1 ? 50U : ref == 2 ? 600U : 0U; }

// Diode beep (Settings > Meter, off by default): OpenOSC's diode tones (5fb025e, its #49, diode_tones.hpp), ported to C.
// A diode-test reading's class, in whole mV: up to 100 (from -2) a short, above 100 and below 450 a likely Schottky,
// 450-900 a silicon junction, OL open; anything else no sound. The bands are approximate (germanium reads as Schottky).
#define METER_DIODE_MIN_MV (-2)
#define METER_DIODE_SHORT_MV 100
#define METER_DIODE_JUNCTION_MV 450
#define METER_DIODE_MAX_MV 900
#define METER_DIODE_CONFIRM 2U  // fresh readings of one class in a row before it counts: a probe contact settles first
enum meter_diode_class { MD_NONE, MD_OPEN, MD_SHORT, MD_SCHOTTKY, MD_JUNCTION, MD_OTHER };
enum meter_diode_tone { MD_TONE_NONE, MD_TONE_SHORT, MD_TONE_JUNCTION, MD_TONE_SCHOTTKY };
struct meter_diode {
    uint8_t cand, count;  // enum meter_diode_class seen last, and how many times in a row (up to CONFIRM)
    bool armed;           // a tone may sound: set by a confirmed OL (and at the start), cleared by meterfmt_diode_played
};
enum meter_diode_class meterfmt_diode_class(const struct meter_decoded *d);  // MD_NONE outside the diode test
void meterfmt_diode_reset(struct meter_diode *t);  // armed, nothing seen: at the start and on a change of function
// One fresh frame: the tone to start now, if any. APPLICABLE false (hold, relative, auto hold, a switch) breaks the
// confirmation without rearming; a frame of another function resets.
enum meter_diode_tone meterfmt_diode_update(struct meter_diode *t, const struct meter_decoded *d, bool applicable);
static inline void meterfmt_diode_played(struct meter_diode *t) { t->armed = false; }
// A short is confirmed now: the held tone sounds while this stays true (it sounds even unarmed, as upstream's)
static inline bool meterfmt_diode_shorting(const struct meter_diode *t) {
    return t->count == METER_DIODE_CONFIRM && t->cand == MD_SHORT;
}

// What the screen and :DMM:MEAS? show: the latest valid reading, frozen by hold, offset by relative
struct meter_session {
    enum meter_func func;      // the session follows the frames' function; a change starts a new one
    bool have, ol, hold, rel;  // have: a reading shown
    double shown;              // base units, relative applied; 0 when OL
    double raw_value;          // the reading before relative
    double rel_ref;
    struct meter_decoded last;  // the frame shown
    char text[14];             // the number shown, in last.unit
    uint32_t n;                // readings in the statistics (OL left out); in auto hold, the readings held
    bool by_range;             // they were last cleared by a range chosen by hand: the trend goes on
    double min, max, sum;
    bool autohold, held;       // auto hold on (it survives a change of function); a reading is held now
    bool ah_cand;              // a steady window has begun: ah_anchor since ah_since
    double ah_anchor, ah_held;  // base units: the window's first reading, the reading held
    uint32_t ah_since;
};

void meterfmt_session_reset(struct meter_session *s, enum meter_func f);  // everything zero (the session must be initialised)
void meterfmt_session_restart(struct meter_session *s, enum meter_func f);  // a new function: as reset, auto hold stays on
void meterfmt_session_feed(struct meter_session *s, const struct meter_decoded *d);
void meterfmt_session_hold(struct meter_session *s, bool on);

// Auto hold (OpenOSC's settled behaviour, #189): the reading is held once it has stayed within METER_AH_STABLE_COUNTS
// of its first value for METER_AH_STABLE_MS; the display stays on it and a later one replaces it only if it is more
// than METER_AH_BAND_COUNTS away and steady again. A reading within METER_AH_ZERO_COUNTS of zero is never taken (leads
// lifted, or not yet connected), nor is OL. Counts are the frame's display counts, so the bands follow the range.
// Min, Max, Avg and n then cover the readings held, not the live ones.
#define METER_AH_STABLE_MS 1000U
#define METER_AH_STABLE_COUNTS 3
#define METER_AH_BAND_COUNTS 10
#define METER_AH_ZERO_COUNTS 10
void meterfmt_session_autohold(struct meter_session *s, bool on);  // on: manual hold off, nothing held yet
bool meterfmt_session_feed_auto(struct meter_session *s, const struct meter_decoded *d, uint32_t now);  // true: held a new reading (beep)
void meterfmt_session_autohold_release(struct meter_session *s);  // let go of the held reading; the next steady one is taken
bool meterfmt_session_rel(struct meter_session *s, bool on);  // on needs a reading that isn't OL
void meterfmt_session_clear_stats(struct meter_session *s);
void meterfmt_session_clear_range(struct meter_session *s);  // the same for a range chosen by hand (by_range)
double meterfmt_session_avg(const struct meter_session *s);   // NaN without readings

// U15 changes range by itself in autorange, and the first frame after it can be false: 0 or the old digits at the
// new scale (OpenOSC #151). A watch remembers the range and decimals of the last frame seen.
#define METER_JUMP_SKIP 1  // frames to leave out after a change of range or decimals
struct meter_rangewatch {
    uint8_t range, decimals, skip;
    bool have, ol;
};
void meterfmt_rangewatch_reset(struct meter_rangewatch *w);
// True if the frame is to be left out: the first METER_JUMP_SKIP frames after its range index (or, for two numbers,
// its decimals) differs from the frame before. Judged on the frame before, not the AUTO flag, which the switching
// frame sometimes lacks.
bool meterfmt_rangewatch(struct meter_rangewatch *w, const struct meter_decoded *d);

// Recent readings for the screen's trend graph: METER_TREND_N columns, each the lowest and highest reading of its slice
// of the span (so the memory is the same from 10 s to 1 h). Base-unit values; NaN a gap, +inf OL (both lo and hi)
#define METER_TREND_N 240
enum { METER_SPAN_10S, METER_SPAN_1MIN, METER_SPAN_10MIN, METER_SPAN_1H, METER_SPANS };
#define METER_SPAN_DEFAULT METER_SPAN_1MIN
uint32_t meterfmt_span_column_ms(unsigned span);  // a column's time: 42, 250, 2500, 15000 ms (240 columns span about 10 s ...)
const char *meterfmt_span_name(unsigned span);    // "10s", "1min", "10min", "1h"
bool meterfmt_span_valid(const void *block);      // the settings block: one byte, below METER_SPANS
struct meter_trend {
    float lo[METER_TREND_N], hi[METER_TREND_N];
    uint16_t first, n;  // oldest column's index, columns held
    uint32_t seq;       // changes with every push and reset
    uint32_t at;        // start of the open column, ms
    float olo, ohi;     // the open column's lowest and highest reading
    bool started, onum, oov, ogap;  // clock running; the open column holds a number, an OL, a gap
};

void meterfmt_trend_reset(struct meter_trend *t);
void meterfmt_trend_push(struct meter_trend *t, float lo, float hi);  // a finished column
// The reading V at NOW (NaN none, +inf OL) joins the open column, which is closed and pushed first if COL_MS have
// passed since it began. A caller that stopped feeding it (hold) just resumes: it closes one column, then starts afresh.
// A column with a number holds its lowest and highest; with no number but an OL it is OL, with only gaps a gap; one
// with no sample is not pushed.
void meterfmt_trend_step(struct meter_trend *t, uint32_t now, uint32_t col_ms, float v);

#endif
