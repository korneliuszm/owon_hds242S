#include "menu_scope.h"

#include "../genwave.h"
#include "../hot.h"
#include "../meteralarm.h"
#include "../meterclamp.h"
#include "../meterfmt.h"
#include "../meterloop.h"

#define COUNT(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))
#define PAGE(name, title, items) const ui_page_t name = {title, items, COUNT(items), 0}

const char *const ui_vdiv_names[] = {"10mV", "20mV", "50mV", "100mV", "200mV", "500mV", "1V", "2V", "5V",
                                     "10V",  "20V",  "50V",  "100V",  "200V",  "500V",  "1kV",   "2kV",   "5kV",   "10kV", 0};
const char *const ui_timebase_names[] = {
    "5ns", "10ns", "20ns", "50ns", "100ns", "200ns", "500ns",
    "1" UI_MICRO "s", "2" UI_MICRO "s", "5" UI_MICRO "s", "10" UI_MICRO "s", "20" UI_MICRO "s", "50" UI_MICRO "s",
    "100" UI_MICRO "s", "200" UI_MICRO "s", "500" UI_MICRO "s",
    "1ms", "2ms", "5ms", "10ms", "20ms", "50ms", "100ms", "200ms", "500ms",
    "1s", "2s", "5s", "10s", 0,
};
const char *const ui_coupling_names[] = {"DC", "AC", 0};
const char *const ui_input_names[] = {"DC", "AC", "GND", 0};
const char *const ui_probe_names[] = {"1X", "10X", "100X", "1000X", 0};
const char *const ui_sweep_names[] = {"Auto", "Normal", "Single", 0};
const char *const ui_shape_names[] = {"Sine", "Square", "Ramp", "Pulse", "Triangle", "Arb", "Timed", 0};
static const char *const sources[] = {"CH1", "CH2", 0};
static const char *const meas_sources[] = {"CH1", "CH2", "Both", 0};  // Both: a strip per channel, 4 items each
static const char *const edges[] = {"Rising", "Falling", 0};
static const char *const tb_modes[] = {"Auto", "Roll", "Normal", 0};  // enum scope_roll
static const char *const trig_points[] = {"10%", "50%", "90%", 0};  // enum scope_tref, from the screen's left
static const char *acq_modes[] = {"Sample", "Peak", 0, 0, 0};  // Hi-res, Average: ui_acq_offer
const char *const ui_avg_names[] = {"2x", "4x", "8x", "16x", "32x", 0};
static const char *const segs[] = {"OFF", "2", "5", "10", "25", "50", "100", "200", 0};  // scope_segments_value's
static const char *const seg_shows[] = {"One", "All", 0};
const char *const ui_span_names[] = {"Screen", "Record", 0};
static const char *const persists[] = {"OFF", "Infinite", 0};
static const char *const interps[] = {"Linear", "Sinc", 0};  // OpenOSC's order
static const char *const dim[] = {"Never", "30s", "1min", "5min", "10min", "30min", 0};
static const char *const autooff[] = {"Never", "10min", "30min", "1h", 0};

static const ui_num_t ch_pos = {-400, 400, 2, 3, "div", false};
static const ui_num_t tb_pos = {-5000, 5000, 2, 4, "div", false};
static const ui_num_t trig_level = {-40000000, 40000000, 3, 8, "V", false};  // mV at the tip: 4 div at 10 kV/div, 1000X
static const ui_num_t trig_time = {1, 1000000000, 3, 10, "us", true};  // ns, OpenOSC's 1 ns to 1 s; steps of a sample
static const ui_num_t trig_hold = {0, 1000000000, 3, 10, "us", true};  // 0 off; up to 1 s as TRIG:HOLD
static const ui_num_t trig_nth = {1, 65535, 0, 5, 0, false};
static const ui_num_t gen_freq = {1, 25000000, 0, 8, "Hz", true};  // the sine's limit; other shapes clamped lower
static const ui_num_t gen_amp = {10, 5000, 3, 4, "Vpp", false};  // mV, at the load (half the limits at 50 ohm: gen.c refuses)
static const char *const gen_loads[] = {"High-Z", "50\x81", 0};  // 50 ohm (UI_OHM)
static const ui_num_t gen_offset = {-2500, 2500, 3, 4, "V", false};
static const ui_num_t brightness = {1, 10, 0, 2, 0, false};

// The rows after Display, the same for both channels
#define CHANNEL_ROWS(base)                                            \
    {"V/div", UI_ITEM_CHOICE, base + 1, ui_vdiv_names},               \
    {"Coupling", UI_ITEM_CHOICE, base + 2, ui_input_names},           \
    {"Probe", UI_ITEM_CHOICE, base + 3, ui_probe_names},              \
    {"Position", UI_ITEM_NUMBER, base + 4, &ch_pos},                  \
    {"BW limit", UI_ITEM_TOGGLE, base + 5, 0},                        \
    {"Fine", UI_ITEM_TOGGLE, base + 6, 0}

// CH1 has no Display row: it is always on (owner, 2026-12-01: CH2 alone would need stock's CH2-only front end)
static const ui_item_t ch1_items[] = {CHANNEL_ROWS(UI_CH1_ON)};
static const ui_item_t ch2_items[] = {{"Display", UI_ITEM_TOGGLE, UI_CH2_ON, 0}, CHANNEL_ROWS(UI_CH2_ON)};
PAGE(ui_ch1_menu, "Channel 1", ch1_items);
PAGE(ui_ch2_menu, "Channel 2", ch2_items);

static const ui_item_t tb_items[] = {
    {"Scale", UI_ITEM_CHOICE, UI_TB_SCALE, ui_timebase_names},
    {"Position", UI_ITEM_NUMBER, UI_TB_POS, &tb_pos},
    {"Trig point", UI_ITEM_CHOICE, UI_TB_TREF, trig_points},
    {"Mode", UI_ITEM_CHOICE, UI_TB_MODE, tb_modes},
    {"Fine", UI_ITEM_TOGGLE, UI_TB_FINE, 0},  // our gateware's: Scale and the arrows step between the list's
};
static PAGE(tb_page, "Timebase", tb_items);

static const ui_item_t trig_items[] = {
    {"Source", UI_ITEM_CHOICE, UI_TRIG_SOURCE, sources},
    {"Edge", UI_ITEM_CHOICE, UI_TRIG_EDGE, edges},
    {"Level", UI_ITEM_NUMBER, UI_TRIG_LEVEL, &trig_level},
    {"Trigger 50%", UI_ITEM_ACTION, UI_AN_LEVEL50, 0},  // also in Analyze; OpenOSC's page order (#201)
    {"Sweep", UI_ITEM_CHOICE, UI_TRIG_SWEEP, ui_sweep_names},
    {"Coupling", UI_ITEM_CHOICE, UI_TRIG_COUPLING, ui_coupling_names},
    {"Force trigger", UI_ITEM_ACTION, UI_TRIG_FORCE, 0},  // also in Analyze
    {"Save on Single", UI_ITEM_TOGGLE, UI_TRIG_SAVE, 0},   // a screenshot of each finished Single
};
ui_page_t ui_trigger_menu = {"Trigger", trig_items, COUNT(trig_items), 0};

// Our gateware's Trigger page: every row with the kinds it shows for (bit k: kind k), in order. The direction row
// is named for what it picks in each kind; Lower is also Timeout's time and the Nth edge's idle time.
static const char *trig_sources[] = {"CH1", "CH2", 0, 0};  // Gen: ui_trigout_offer
static const char *const trgouts[] = {"OFF", "Comp", "Gen Out", 0};
static const char *const trgout_signals[] = {"Trigger", "Gen cycle", 0};
static const char *const trgout_levels[] = {"1.8V", "2.5V", "3.3V", 0};
static const ui_num_t trgout_width = {8, 500000, 3, 6, "us", true};  // ns, steps of a clock
static const ui_item_t trgout_items[] = {
    {"Output", UI_ITEM_CHOICE, UI_TRGOUT, trgouts},
    {"Signal", UI_ITEM_CHOICE, UI_TRGOUT_SIGNAL, trgout_signals},
    {"Width", UI_ITEM_NUMBER, UI_TRGOUT_WIDTH, &trgout_width},
    {"Level", UI_ITEM_CHOICE, UI_TRGOUT_LEVEL, trgout_levels},
    {"Inverted", UI_ITEM_TOGGLE, UI_TRGOUT_INVERT, 0},
};
static PAGE(trgout_page, "Trigger out", trgout_items);
static bool trgout_offered;
static const char *trig_kind_names[] = {"Edge", "Pulse", "Runt", "Window", "Slope", "Timeout", "Nth edge", 0, 0, 0};  // UART: ui_serial_offer
static const char *const ser_events[] = {"Start", "Stop", "Data", "Parity error", "Framing error", 0};  // scope.h enum scope_serial_event
static const char *const ser_quals[] = {"Equal", "Not equal", "Greater", "Less", 0};
static const char *const ser_bases[] = {"HEX", "ASCII", 0};
static const ui_num_t ser_value = {0, 255, UI_NUM_HEX, 2, 0, false};
static const ui_num_t ser_burst = {0, 4096, 0, 4, 0, false};         // 0: off
static const ui_num_t ser_idle = {1, 10000000, 3, 8, "ms", true};    // us, 1 us to 10 s
static const char *const i2c_events[] = {"Start", "Stop", "Restart", "Address", "Data", "No ACK", 0};  // scope.h enum scope_i2c_event
static const char *const i2c_dirs[] = {"Either", "Read", "Write", 0};
static const char *const i2c_quals[] = {"Any", "Equal", "Not equal", "Greater", "Less", 0};
static const char *const i2c_acks[] = {"Any", "ACK", "No ACK", 0};
static const ui_num_t i2c_addr = {0, UI_I2C_ADDR_ANY, UI_NUM_HEX, 2, 0, false};
static const char *const polarities[] = {"Positive", "Negative", 0};
static const char *const edges3[] = {"Rising", "Falling", "Either", 0};  // scope_can_either()'s kinds
static const char *const polarities3[] = {"Positive", "Negative", "Either", 0};
static const char *const windows[] = {"Enter", "Exit", 0};
static const char *const stays[] = {"High", "Low", 0};
static const char *const couplings3[] = {"DC", "AC", "LF reject", 0};  // scope.h enum scope_trig_coupling
static const char *const whens[] = {"Greater", "Less", "Inside", "Outside", "Any", 0};  // scope.h enum scope_when
#define K_ALL 0x1FFU
#define K_EDGE 0x01U
#define K_PULSE 0x02U
#define K_RUNT 0x04U
#define K_WINDOW 0x08U
#define K_SLOPE 0x10U
#define K_TIMEOUT 0x20U
#define K_NTH 0x40U
#define K_UART 0x80U
#define K_I2C 0x100U
static const ui_item_t trig_all[] = {
    {"Type", UI_ITEM_CHOICE, UI_TRIG_KIND, trig_kind_names},
    {"Source", UI_ITEM_CHOICE, UI_TRIG_SOURCE, trig_sources},
    {"SDA", UI_ITEM_CHOICE, UI_I2C_SDA, sources},
    {"Edge", UI_ITEM_CHOICE, UI_TRIG_EDGE, edges3},
    {"Edge", UI_ITEM_CHOICE, UI_TRIG_EDGE, edges},
    {"Polarity", UI_ITEM_CHOICE, UI_TRIG_EDGE, polarities},
    {"Polarity", UI_ITEM_CHOICE, UI_TRIG_EDGE, polarities3},
    {"Window", UI_ITEM_CHOICE, UI_TRIG_EDGE, windows},
    {"Slope", UI_ITEM_CHOICE, UI_TRIG_EDGE, edges},
    {"Stays", UI_ITEM_CHOICE, UI_TRIG_EDGE, stays},
    {"Event", UI_ITEM_CHOICE, UI_SER_EVENT, ser_events},
    {"Compare", UI_ITEM_CHOICE, UI_SER_QUAL, ser_quals},
    {"Value", UI_ITEM_NUMBER, UI_SER_VALUE, &ser_value},
    {"Base", UI_ITEM_CHOICE, UI_SER_BASE, ser_bases},
    {"Burst", UI_ITEM_NUMBER, UI_SER_BURST, &ser_burst},
    {"Idle", UI_ITEM_NUMBER, UI_SER_IDLE, &ser_idle},
    {"Event", UI_ITEM_CHOICE, UI_I2C_EVENT, i2c_events},
    {"Address", UI_ITEM_NUMBER, UI_I2C_ADDR, &i2c_addr},
    {"Read/Write", UI_ITEM_CHOICE, UI_I2C_DIR, i2c_dirs},
    {"Compare", UI_ITEM_CHOICE, UI_I2C_QUAL, i2c_quals},
    {"Data", UI_ITEM_NUMBER, UI_I2C_DATA, &ser_value},
    {"Byte", UI_ITEM_NUMBER, UI_I2C_BYTE, &ser_burst},  // 0: any
    {"ACK", UI_ITEM_CHOICE, UI_I2C_ACK, i2c_acks},
    {"Level of", UI_ITEM_CHOICE, UI_TRIG_SOURCE, sources},
    {"Level", UI_ITEM_NUMBER, UI_TRIG_LEVEL, &trig_level},
    {"Level 2", UI_ITEM_NUMBER, UI_TRIG_LEVEL2, &trig_level},
    {"When", UI_ITEM_CHOICE, UI_TRIG_WHEN, whens},
    {"Lower", UI_ITEM_NUMBER, UI_TRIG_TLOW, &trig_time},
    {"Upper", UI_ITEM_NUMBER, UI_TRIG_TUP, &trig_time},
    {"Time", UI_ITEM_NUMBER, UI_TRIG_TLOW, &trig_time},
    {"Idle", UI_ITEM_NUMBER, UI_TRIG_TLOW, &trig_time},
    {"Count", UI_ITEM_NUMBER, UI_TRIG_NTH, &trig_nth},
    {"Trigger 50%", UI_ITEM_ACTION, UI_AN_LEVEL50, 0},
    {"Sweep", UI_ITEM_CHOICE, UI_TRIG_SWEEP, ui_sweep_names},
    {"Coupling", UI_ITEM_CHOICE, UI_TRIG_COUPLING, couplings3},
    {"Noise reject", UI_ITEM_TOGGLE, UI_TRIG_NOISE, 0},
    {"Holdoff", UI_ITEM_NUMBER, UI_TRIG_HOLD, &trig_hold},
    {"Force trigger", UI_ITEM_ACTION, UI_TRIG_FORCE, 0},
    {"Save on Single", UI_ITEM_TOGGLE, UI_TRIG_SAVE, 0},
    {"Trigger out", UI_ITEM_MENU, 0, &trgout_page},  // the last: left out unless offered
};
static const uint16_t trig_kinds[] = {
    K_ALL, K_ALL & ~K_I2C, K_I2C, K_EDGE, K_NTH, K_PULSE, K_RUNT, K_WINDOW, K_SLOPE, K_TIMEOUT, K_UART, K_UART, K_UART,
    K_UART, K_UART, K_UART, K_I2C, K_I2C, K_I2C, K_I2C, K_I2C, K_I2C, K_I2C, K_I2C, K_ALL, K_RUNT | K_WINDOW | K_SLOPE, K_PULSE | K_SLOPE, K_PULSE | K_SLOPE, K_PULSE | K_SLOPE,
    K_TIMEOUT, K_NTH, K_NTH, K_ALL, K_ALL, K_ALL & ~(K_UART | K_I2C), K_ALL, K_ALL, K_ALL, K_ALL, K_ALL,
};
_Static_assert(sizeof trig_kinds == sizeof trig_kinds[0] * COUNT(trig_all), "the kinds of every row");
_Static_assert(COUNT(trig_kind_names) == UI_TRIG_KINDS + 1, "a name per kind");
#define TRIG_ROWS_MAX 18U  // I2C's
static ui_item_t trig_rows[TRIG_ROWS_MAX];

// Run only when the kind changes: linked past the fast flash
SLOW static void trig_rebuild(uint8_t want) {
    unsigned n = 0;
    for (unsigned i = 0; i < COUNT(trig_all) - (trgout_offered ? 0U : 1U) && want != 0xFF; i++) {
        if ((trig_kinds[i] >> want & 1U) && n < TRIG_ROWS_MAX) trig_rows[n++] = trig_all[i];
    }
    ui_trigger_menu.items = want == 0xFF ? trig_items : trig_rows;
    ui_trigger_menu.count = (uint8_t)(want == 0xFF ? COUNT(trig_items) : n);
}

static uint8_t shown = 0xFF;  // the kind the rows hold; 0xFF stock's, 0xFE to be built again

void ui_trigout_offer(bool on) {
    trig_sources[2] = on ? "Gen" : 0;
    trgout_offered = on;
    shown = 0xFE;
}

SLOW void ui_serial_offer(bool uart, bool i2c) {
    trig_kind_names[UI_TRIG_KINDS - 2] = uart ? "UART" : 0;
    trig_kind_names[UI_TRIG_KINDS - 1] = uart && i2c ? "I2C" : 0;
}

unsigned ui_trig_rows(bool kinds, unsigned kind) {
    uint8_t want = kinds && kind < UI_TRIG_KINDS ? (uint8_t)kind : 0xFFU;
    if (want != shown) {
        shown = want;
        trig_rebuild(want);
    }
    return ui_trigger_menu.count;
}

static const ui_item_t acq_items[] = {
    {"Mode", UI_ITEM_CHOICE, UI_ACQ_MODE, acq_modes},
    {"Averages", UI_ITEM_CHOICE, UI_ACQ_AVG, ui_avg_names},  // with Average
    {"Segments", UI_ITEM_CHOICE, UI_ACQ_SEGS, segs},
    {"Show", UI_ITEM_CHOICE, UI_ACQ_SEG_SHOW, seg_shows},
};
static ui_page_t acq_page = {"Acquire", acq_items, 1, 0};

// A list ends at its first 0: no image has averaging without Hi-res, nor segments without averaging
void ui_acq_offer(bool hires, bool average, bool segments) {
    acq_modes[2] = hires ? "Hi-res" : 0;
    acq_modes[3] = average ? "Average" : 0;
    acq_page.count = average && segments ? 4 : average ? 2 : 1;
}

static const ui_item_t meas_items[] = {
    {"Source", UI_ITEM_CHOICE, UI_MEAS_SOURCE, meas_sources},
    {"Span", UI_ITEM_CHOICE, UI_MEAS_SPAN, ui_span_names},
    {"Counter", UI_ITEM_TOGGLE, UI_MEAS_COUNTER, 0},
    {"Frequency", UI_ITEM_TOGGLE, UI_MEAS_FREQ, 0},
    {"Period", UI_ITEM_TOGGLE, UI_MEAS_PERIOD, 0},
    {"Peak-peak", UI_ITEM_TOGGLE, UI_MEAS_PKPK, 0},
    {"Amplitude", UI_ITEM_TOGGLE, UI_MEAS_AMP, 0},  // top minus base (2026-12-04)
    {"Maximum", UI_ITEM_TOGGLE, UI_MEAS_MAX, 0},
    {"Minimum", UI_ITEM_TOGGLE, UI_MEAS_MIN, 0},
    {"Mean", UI_ITEM_TOGGLE, UI_MEAS_MEAN, 0},
    {"RMS", UI_ITEM_TOGGLE, UI_MEAS_RMS, 0},
    {"Rise time", UI_ITEM_TOGGLE, UI_MEAS_RISE, 0},
    {"Fall time", UI_ITEM_TOGGLE, UI_MEAS_FALL, 0},
    {"Duty", UI_ITEM_TOGGLE, UI_MEAS_DUTY, 0},
};
PAGE(ui_measure_menu, "Measure", meas_items);

static const ui_item_t gen_items[] = {
    {"Output", UI_ITEM_TOGGLE, UI_GEN_OUTPUT, 0},
    {"Shape", UI_ITEM_CHOICE, UI_GEN_SHAPE, ui_shape_names},
    {"Wave", UI_ITEM_CHOICE, UI_GEN_WAVE, genwave_choices},  // what Arb plays: a library shape or User
    {"Frequency", UI_ITEM_NUMBER, UI_GEN_FREQ, &gen_freq},
    {"Amplitude", UI_ITEM_NUMBER, UI_GEN_AMP, &gen_amp},
    {"Offset", UI_ITEM_NUMBER, UI_GEN_OFFSET, &gen_offset},
    {"Load", UI_ITEM_CHOICE, UI_GEN_LOAD, gen_loads},
};
PAGE(ui_gen_menu, "Generator", gen_items);

const char *const ui_decode_names[] = {"OFF", "UART", "I2C", "SPI", "RS-232", "RS-485", "LIN", "CAN", "Modbus", "1-Wire", "MDIO", "IR", "WS2812", 0};  // OFF as the switches
static const char *const dec_inputs[] = {"CH1-CH2", "Receiver", 0};  // RS-485, CAN: the pair, or an RO/RXD pin on Source
static const char *const dec_views[] = {"Strip", "Table", 0};
static const char *const dec_radixes[] = {"Hex", "ASCII", "Dec", 0};  // decode_scpi.h's enum decode_radix
static const char *const bauds[] = {"Auto", "1200", "2400", "4800", "9600", "19200", "38400", "57600", "115200",
                                    "230400", "460800", "921600", 0};
const long ui_baud_rates[UI_BAUD_N] = {0, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600};
_Static_assert(sizeof bauds / sizeof bauds[0] == UI_BAUD_N + 1, "one name per rate");
static const char *const can_rates[] = {"Auto", "10k", "20k", "50k", "100k", "125k", "250k", "500k", "800k", "1M", 0};
const long ui_can_rates[UI_CAN_RATE_N] = {0, 10000, 20000, 50000, 100000, 125000, 250000, 500000, 800000, 1000000};
_Static_assert(sizeof can_rates / sizeof can_rates[0] == UI_CAN_RATE_N + 1, "one name per rate");
static const ui_item_t dec_items[] = {
    {"Protocol", UI_ITEM_CHOICE, UI_DEC_PROTO, ui_decode_names},
    {"Input", UI_ITEM_CHOICE, UI_DEC_INPUT, dec_inputs},  // RS-485 and CAN
    {"Source", UI_ITEM_CHOICE, UI_DEC_SOURCE, sources},  // UART data, I2C SDA, SPI clock, MDC; 1-Wire, IR, WS2812
    {"Baud", UI_ITEM_CHOICE, UI_DEC_BAUD, bauds},
    {"Bit rate", UI_ITEM_CHOICE, UI_DEC_BITRATE, can_rates},  // CAN only
    {"View", UI_ITEM_CHOICE, UI_DEC_VIEW, dec_views},  // the strip over the grid, or a table instead of the traces
    {"Show as", UI_ITEM_CHOICE, UI_DEC_RADIX, dec_radixes},  // UART, RS-232, RS-485 data (DEC:UART:RAD)
    {"Log", UI_ITEM_TOGGLE, UI_DEC_LOG, 0},  // what is decoded, kept in the data flash (DEC:LOG:STAT)
#ifdef BOARD_HDS242S_V12
    {"Diagnostics", UI_ITEM_ACTION, UI_DEC_DIAG, 0},
#endif
};
static PAGE(dec_page, "Decode", dec_items);

#ifdef BOARD_HDS242S_V12
// The FFT view (fft_app.c): a spectrum of the stopped or running record over the grid
static const char *const fft_windows[] = {"Hann", "Blackman", "Rect", 0};  // fft.h's order
static const char *const fft_points[] = {"1024", "2048", "4096", 0};
static const char *const fft_units[] = {"dB", "Linear", 0};
static const char *const fft_ref_names[] = {"Auto", "+40dBV", "+30dBV", "+20dBV", "+10dBV", "0dBV", "-10dBV", "-20dBV", "-30dBV", "-40dBV", 0};
static const char *const fft_range_names[] = {"Auto", "10V", "5V", "2V", "1V", "500mV", "200mV", "100mV", "50mV", "20mV", "10mV", "5mV", "2mV", "1mV", 0};
static const char *const fft_markers[] = {"Peak", "Cursor", 0};
static const ui_item_t fft_items[] = {
    {"Show", UI_ITEM_TOGGLE, UI_FFT_SHOW, 0},
    {"Source", UI_ITEM_CHOICE, UI_FFT_SOURCE, sources},
    {"Window", UI_ITEM_CHOICE, UI_FFT_WINDOW, fft_windows},
    {"Points", UI_ITEM_CHOICE, UI_FFT_POINTS, fft_points},
    {"Unit", UI_ITEM_CHOICE, UI_FFT_UNIT, fft_units},
    {"Top (dB)", UI_ITEM_CHOICE, UI_FFT_REF, fft_ref_names},
    {"Top (lin)", UI_ITEM_CHOICE, UI_FFT_RANGE, fft_range_names},
    {"Marker", UI_ITEM_CHOICE, UI_FFT_MARKER, fft_markers},
};
static PAGE(fft_page, "FFT", fft_items);

// The X-Y view and the component tester (xy_app.c)
static const char *const xy_modes[] = {"Off", "X-Y", "Component", 0};
static const char *const xy_freqs[] = {"50Hz", "500Hz", "5kHz", 0};
static const char *const xy_resistors[] = {"100\x81", "1k\x81", "2k\x81", "10k\x81", "100k\x81", 0};  // \x81: UI_OHM
static const ui_item_t xy_items[] = {
    {"Show", UI_ITEM_CHOICE, UI_XY_MODE, xy_modes},
    {"Test freq", UI_ITEM_CHOICE, UI_XY_FREQ, xy_freqs},
    {"Resistor", UI_ITEM_CHOICE, UI_XY_RES, xy_resistors},
};
static PAGE(xy_page, "X-Y", xy_items);
#endif

// Cursors, Measurements and Decode on F1-F3 (F4 closes)
static const ui_item_t analyze_items[] = {
    {"Cursors", UI_ITEM_TOGGLE, UI_DISP_CURSORS, 0},
    {"Measure", UI_ITEM_MENU, 0, &ui_measure_menu},  // the page's name; it fits the F2 card
    {"Decode", UI_ITEM_MENU, 0, &dec_page},
#ifdef BOARD_HDS242S_V12
    {"FFT", UI_ITEM_MENU, 0, &fft_page},
    {"X-Y", UI_ITEM_MENU, 0, &xy_page},
#endif
    {"Auto Setup", UI_ITEM_ACTION, UI_AN_AUTOSET, 0},
    {"Home view", UI_ITEM_ACTION, UI_AN_HOME, 0},
    {"Trigger 50%", UI_ITEM_ACTION, UI_AN_LEVEL50, 0},
    {"Force trigger", UI_ITEM_ACTION, UI_TRIG_FORCE, 0},
    {"Readouts", UI_ITEM_TOGGLE, UI_DISP_READOUTS, 0},
};
static const uint8_t analyze_jump[3] = {0, 1, 2};
const ui_page_t ui_analyze_menu = {"Analyze", analyze_items, COUNT(analyze_items), analyze_jump};

static const ui_item_t disp_items[] = {
    {"Grid", UI_ITEM_TOGGLE, UI_DISP_GRID, 0},  // frame and dots together: one palette entry (CD)
    {"Readouts", UI_ITEM_TOGGLE, UI_DISP_READOUTS, 0},
    {"Cursors", UI_ITEM_TOGGLE, UI_DISP_CURSORS, 0},
    {"Persistence", UI_ITEM_CHOICE, UI_DISP_PERSIST, persists},  // from here on: ui_disp_offer
    {"Clear display", UI_ITEM_ACTION, UI_DISP_CLEAR, 0},
    {"Interpolation", UI_ITEM_CHOICE, UI_DISP_INTERP, interps},
    {"Thin trace", UI_ITEM_TOGGLE, UI_DISP_THIN, 0},
};
#define DISP_STOCK (COUNT(disp_items) - 4U)
static ui_page_t disp_page = {"Display", disp_items, DISP_STOCK, 0};

void ui_disp_offer(bool ours) { disp_page.count = (uint8_t)(ours ? COUNT(disp_items) : DISP_STOCK); }

// Reference waveforms: Save stores the source's screen in the slot and shows it; R1-R4: Off, Fixed (where it was
// seen) or Follow (at its channel's V/div and position now)
static const char *const ref_slots[] = {"R1", "R2", "R3", "R4", 0};
static const char *const ref_modes[] = {"OFF", "Fixed", "Follow", 0};
static const ui_item_t ref_items[] = {
    {"Source", UI_ITEM_CHOICE, UI_REF_SOURCE, sources},
    {"Slot", UI_ITEM_CHOICE, UI_REF_SLOT, ref_slots},
    {"Save", UI_ITEM_ACTION, UI_REF_SAVE, 0},
    {"Clear", UI_ITEM_ACTION, UI_REF_CLEAR, 0},
    {"R1", UI_ITEM_CHOICE, UI_REF_SHOW1, ref_modes},
    {"R2", UI_ITEM_CHOICE, UI_REF_SHOW1 + 1, ref_modes},
    {"R3", UI_ITEM_CHOICE, UI_REF_SHOW1 + 2, ref_modes},
    {"R4", UI_ITEM_CHOICE, UI_REF_SHOW1 + 3, ref_modes},
};
PAGE(ui_reference_menu, "Reference", ref_items);

// The System rows every screen shares (sysmenu.c serves them); the scope's page adds its calibration rows
// System > Wake on: what restarts Dim after and Auto off besides keys (wake.h's order; OpenOSC #169)
static const char *const wakes[] = {"Keys only", "Meter", "Scope", "Both", 0};
const char *const ui_scheme_names[] = {"Standard", "High contrast", 0};  // scheme.h

#define SYSTEM_ROWS                                                  \
    {"Brightness", UI_ITEM_NUMBER, UI_SYS_BRIGHTNESS, &brightness},  \
    {"Colors", UI_ITEM_CHOICE, UI_SYS_SCHEME, ui_scheme_names},     \
    {"Dim after", UI_ITEM_CHOICE, UI_SYS_DIM, dim},                  \
    {"Auto off", UI_ITEM_CHOICE, UI_SYS_AUTOOFF, autooff},           \
    {"Wake on", UI_ITEM_CHOICE, UI_SYS_WAKE, wakes},                 \
    {"Key beep", UI_ITEM_TOGGLE, UI_SYS_BEEP, 0},                    \
    {"Restore defaults", UI_ITEM_ACTION, UI_SYS_DEFAULTS, 0}

static const ui_item_t sys_items[] = {
    SYSTEM_ROWS,
    {"Self calibration", UI_ITEM_ACTION, UI_SYS_SELFCAL, 0},
    {"Trim results", UI_ITEM_ACTION, UI_SYS_TRIMS, 0},
    {"Reset trims", UI_ITEM_ACTION, UI_SYS_TRIMRESET, 0},
    {"FPGA image", UI_ITEM_ACTION, UI_SYS_FPGA, 0},
    {"About", UI_ITEM_ACTION, UI_SYS_ABOUT, 0},
};
static PAGE(sys_page, "System", sys_items);

static const ui_item_t sys_common_items[] = {SYSTEM_ROWS, {"About", UI_ITEM_ACTION, UI_SYS_ABOUT, 0}};
PAGE(ui_system_menu, "System", sys_common_items);

// The meter's Settings (System on the meter screen)
static const char *const meter_spans[] = {"10s", "1min", "10min", "1h", 0};  // meterfmt_span_name's
const char *const ui_log_intervals[] = {"1s", "2s", "5s", "10s", "30s", "1min", "2min", "5min", "10min", 0};  // mlog.h's
// Red first: index 0 is the stored default (owner, 2026-12-04: red digits at 120 V AC); White leaves them unchanged
const char *const ui_warn_colours[] = {"Red", "Orange", "Yellow", "Pink", "Violet", "Blue", "Green", "White", 0};
const uint8_t ui_warn_colour_ids[] = {UI_RED, UI_ACCENT, UI_CH1, UI_PINK, UI_VIOLET, UI_CH2, UI_GREEN, 0};
_Static_assert(sizeof ui_warn_colours / sizeof ui_warn_colours[0] == METER_HV_COLOURS + 1, "a name per colour");
_Static_assert(sizeof ui_warn_colour_ids == METER_HV_COLOURS, "a colour per name");
static const ui_num_t hv_volts = {METER_HV_MIN, METER_HV_MAX, 0, 3, "V", false};
const char *const ui_dbm_refs[] = {"OFF", "50\x81", "600\x81", 0};  // ohm (UI_OHM); OFF as the switches
_Static_assert(sizeof ui_dbm_refs / sizeof ui_dbm_refs[0] == METER_DBM_REFS + 1, "a name per reference");

// The 4-20 mA loop (OpenOSC b8a6df53), a view of mA DC: F4 in current steps DC, AC, then it
static const ui_num_t loop_end = {METERLOOP_MIN, METERLOOP_MAX, 1, 7, 0, false};
static const char *const loop_res[] = {"0.1", "1", 0};
static const char *const loop_inputs[] = {"4-20mA", "0-20mA", 0};
static const char *const loop_xfers[] = {"Linear", "Square root", 0};
static const char *const loop_digits[] = {"mA", "Scaled", 0};
static const ui_item_t loop_items[] = {
    {"Preset", UI_ITEM_CHOICE, UI_METER_LOOP_PRESET, meterloop_preset_names},
    {"Low value", UI_ITEM_NUMBER, UI_METER_LOOP_LOW, &loop_end},  // at 4 mA, or 0 mA with a 0-20 mA input
    {"20mA value", UI_ITEM_NUMBER, UI_METER_LOOP_HIGH, &loop_end},
    {"Unit", UI_ITEM_CHOICE, UI_METER_LOOP_UNIT, meterloop_unit_names},
    {"Resolution", UI_ITEM_CHOICE, UI_METER_LOOP_RES, loop_res},
    {"Input span", UI_ITEM_CHOICE, UI_METER_LOOP_INPUT, loop_inputs},
    {"Transfer", UI_ITEM_CHOICE, UI_METER_LOOP_XFER, loop_xfers},
    {"NAMUR NE43", UI_ITEM_TOGGLE, UI_METER_LOOP_NAMUR, 0},
    {"Big digits", UI_ITEM_CHOICE, UI_METER_LOOP_DIGITS, loop_digits},
    {"Reset to 0-100%", UI_ITEM_ACTION, UI_METER_LOOP_RESET, 0},
};
static PAGE(loop_page, "4-20mA loop", loop_items);

// A current clamp on the voltage inputs (meterclamp.h)
static const ui_num_t clamp_factor = {METERCLAMP_MIN, METERCLAMP_MAX, 2, 7, "mV/A", false};
static const ui_item_t clamp_items[] = {
    {"Clamp", UI_ITEM_TOGGLE, UI_METER_CLAMP, 0},
    {"Preset", UI_ITEM_CHOICE, UI_METER_CLAMP_PRESET, meterclamp_preset_names},
    {"Factor", UI_ITEM_NUMBER, UI_METER_CLAMP_FACTOR, &clamp_factor},
};
static PAGE(clamp_page, "Current clamp", clamp_items);

// The limit alarm (meteralarm.h): the limits in the Unit row's unit
static const ui_num_t alarm_limit = {-METERALARM_MAX, METERALARM_MAX, 3, 8, 0, false};
static const ui_item_t alarm_items[] = {
    {"Alarm", UI_ITEM_CHOICE, UI_METER_ALARM, meteralarm_mode_names},
    {"Unit", UI_ITEM_CHOICE, UI_METER_ALARM_UNIT, meteralarm_unit_names},
    {"High limit", UI_ITEM_NUMBER, UI_METER_ALARM_HIGH, &alarm_limit},
    {"Low limit", UI_ITEM_NUMBER, UI_METER_ALARM_LOW, &alarm_limit},
};
static PAGE(alarm_page, "Limit alarm", alarm_items);

static const ui_item_t meter_items[] = {
    {"Log", UI_ITEM_TOGGLE, UI_METER_LOG, 0},
    {"Log interval", UI_ITEM_CHOICE, UI_METER_LOGINT, ui_log_intervals},
    {"Trend span", UI_ITEM_CHOICE, UI_METER_SPAN, meter_spans},
    {"Trend graph", UI_ITEM_TOGGLE, UI_METER_TREND, 0},
    {"Auto hold", UI_ITEM_TOGGLE, UI_METER_AUTOHOLD, 0},
    {"Diode beep", UI_ITEM_TOGGLE, UI_METER_DIODE, 0},
    {"dBm", UI_ITEM_CHOICE, UI_METER_DBM, ui_dbm_refs},
    {"4-20mA loop", UI_ITEM_MENU, 0, &loop_page},
    {"Voltage warning", UI_ITEM_TOGGLE, UI_METER_HV, 0},
    {"Warn at DC", UI_ITEM_NUMBER, UI_METER_HV_DC, &hv_volts},
    {"Warn at AC", UI_ITEM_NUMBER, UI_METER_HV_AC, &hv_volts},
    {"Warning color", UI_ITEM_CHOICE, UI_METER_HV_COLOUR, ui_warn_colours},
    {"Debug line", UI_ITEM_TOGGLE, UI_METER_DEBUG, 0},
    {"Current clamp", UI_ITEM_MENU, 0, &clamp_page},
    {"Limit alarm", UI_ITEM_MENU, 0, &alarm_page},
};
static PAGE(meter_page, "Meter", meter_items);
static const ui_item_t meter_root_items[] = {
    {"Battery test", UI_ITEM_ACTION, UI_METER_BATTERY, 0},  // first: System, then F1 starts it
    {"Meter", UI_ITEM_MENU, 0, &meter_page},
    {"System", UI_ITEM_MENU, 0, &ui_system_menu},
};
const ui_page_t ui_meter_settings = {"Settings", meter_root_items, COUNT(meter_root_items), 0};

#define ROOT_HEAD                                          \
    {"Channel 1", UI_ITEM_MENU, 0, &ui_ch1_menu},          \
    {"Channel 2", UI_ITEM_MENU, 0, &ui_ch2_menu},          \
    {"Trigger", UI_ITEM_MENU, 0, &ui_trigger_menu},        \
    {"Timebase", UI_ITEM_MENU, 0, &tb_page},               \
    {"Acquire", UI_ITEM_MENU, 0, &acq_page},               \
    {"Measure", UI_ITEM_MENU, 0, &ui_measure_menu},        \
    {"Decode", UI_ITEM_MENU, 0, &dec_page},                \
    {"Display", UI_ITEM_MENU, 0, &disp_page},              \
    {"Reference", UI_ITEM_MENU, 0, &ui_reference_menu}
static const ui_item_t root_items[] = {
    ROOT_HEAD,
    {"Generator", UI_ITEM_MENU, 0, &ui_gen_menu},
    {"System", UI_ITEM_MENU, 0, &sys_page},
};
static const ui_item_t root_nogen_items[] = {
    ROOT_HEAD,
    {"System", UI_ITEM_MENU, 0, &sys_page},
};
// System opens Settings; F1-F3 jump to Channel 1, Channel 2 and Trigger (two presses), the rest by Up/Down
static const uint8_t root_jump[3] = {0, 1, 2};
const ui_page_t ui_settings_menu = {"Settings", root_items, COUNT(root_items), root_jump};
const ui_page_t ui_settings_nogen_menu = {"Settings", root_nogen_items, COUNT(root_nogen_items), root_jump};
