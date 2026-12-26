// The scope's settings menu as static tables. Ids name the settings; the application maps them to hardware.
#ifndef UI_MENU_SCOPE_H
#define UI_MENU_SCOPE_H

#include "menu.h"

#define UI_CH_STRIDE 0x10  // CH2's id = CH1's + stride

enum {
    UI_CH1_ON = 0x10, UI_CH1_VDIV, UI_CH1_COUPLING, UI_CH1_PROBE, UI_CH1_POS, UI_CH1_BWLIMIT, UI_CH1_FINE,
    UI_CH2_ON = 0x20, UI_CH2_VDIV, UI_CH2_COUPLING, UI_CH2_PROBE, UI_CH2_POS, UI_CH2_BWLIMIT, UI_CH2_FINE,
    UI_TB_SCALE = 0x30, UI_TB_POS, UI_TB_MODE, UI_TB_TREF, UI_TB_FINE,
    UI_TRIG_SOURCE = 0x40, UI_TRIG_EDGE, UI_TRIG_LEVEL, UI_TRIG_SWEEP, UI_TRIG_COUPLING, UI_TRIG_NOISE, UI_TRIG_FORCE,
    UI_TRIG_SAVE, UI_TRIG_KIND, UI_TRIG_LEVEL2, UI_TRIG_WHEN, UI_TRIG_TLOW, UI_TRIG_TUP, UI_TRIG_HOLD, UI_TRIG_NTH,
    UI_ACQ_MODE = 0x50, UI_ACQ_AVG, UI_ACQ_SEGS, UI_ACQ_SEG_SHOW,  // Averages: our gateware's (the MCU has no RAM for them; owner, 2026-12-01)
    UI_MEAS_SOURCE = 0x60, UI_MEAS_SPAN, UI_MEAS_COUNTER, UI_MEAS_FREQ, UI_MEAS_PERIOD, UI_MEAS_PKPK,
    UI_MEAS_MAX, UI_MEAS_MIN, UI_MEAS_MEAN, UI_MEAS_RMS, UI_MEAS_RISE, UI_MEAS_FALL, UI_MEAS_DUTY, UI_MEAS_AMP,
    UI_DISP_GRID = 0x71, UI_DISP_READOUTS, UI_DISP_CURSORS, UI_DISP_PERSIST, UI_DISP_CLEAR, UI_DISP_INTERP, UI_DISP_THIN,
    UI_SYS_BRIGHTNESS = 0x80, UI_SYS_DIM, UI_SYS_AUTOOFF, UI_SYS_BEEP, UI_SYS_DEFAULTS,
    UI_SYS_ABOUT, UI_SYS_SELFCAL, UI_SYS_TRIMS, UI_SYS_TRIMRESET, UI_SYS_WAKE, UI_SYS_SCHEME,
    UI_SYS_FPGA,
    UI_GEN_OUTPUT = 0x90, UI_GEN_SHAPE, UI_GEN_FREQ, UI_GEN_AMP, UI_GEN_OFFSET, UI_GEN_LOAD, UI_GEN_WAVE,
    UI_DEC_PROTO = 0xA0, UI_DEC_SOURCE, UI_DEC_BAUD, UI_DEC_VIEW, UI_DEC_INPUT, UI_DEC_BITRATE, UI_DEC_RADIX, UI_DEC_LOG, UI_DEC_DIAG,
    UI_AN_AUTOSET = 0xB0, UI_AN_HOME, UI_AN_LEVEL50,
    UI_METER_SPAN = 0xC0, UI_METER_TREND, UI_METER_AUTOHOLD, UI_METER_DEBUG, UI_METER_LOG, UI_METER_LOGINT,
    UI_METER_HV, UI_METER_HV_DC, UI_METER_HV_AC, UI_METER_HV_COLOUR, UI_METER_DBM, UI_METER_DIODE,
    UI_FFT_SHOW = 0x100, UI_FFT_SOURCE, UI_FFT_WINDOW, UI_FFT_POINTS, UI_FFT_UNIT, UI_FFT_REF, UI_FFT_RANGE, UI_FFT_MARKER,
    UI_XY_MODE = 0x110, UI_XY_FREQ, UI_XY_RES,  // Analyze > X-Y (xy_app.h's fields)
    UI_METER_ALARM = UI_METER_DIODE + 1, UI_METER_ALARM_UNIT, UI_METER_ALARM_HIGH, UI_METER_ALARM_LOW,  // Meter > Limit alarm
    UI_METER_BATTERY = 0x120,  // the battery test (battest.h)
    UI_TRGOUT = 0xE0, UI_TRGOUT_SIGNAL, UI_TRGOUT_WIDTH, UI_TRGOUT_LEVEL, UI_TRGOUT_INVERT,  // Trigger > Trigger out
    UI_REF_SOURCE = 0xD0, UI_REF_SLOT, UI_REF_SAVE, UI_REF_CLEAR, UI_REF_SHOW1,  // R2-R4: UI_REF_SHOW1 + 1..3
    // Meter > 4-20mA loop, in OpenOSC's row order (its SYST:DMM:CONT LOOP... rows)
    UI_METER_LOOP_PRESET = 0xE0, UI_METER_LOOP_LOW, UI_METER_LOOP_HIGH, UI_METER_LOOP_UNIT, UI_METER_LOOP_RES,
    UI_METER_LOOP_INPUT, UI_METER_LOOP_XFER, UI_METER_LOOP_NAMUR, UI_METER_LOOP_DIGITS, UI_METER_LOOP_RESET,
    UI_METER_CLAMP, UI_METER_CLAMP_PRESET, UI_METER_CLAMP_FACTOR,  // Meter > Current clamp
    UI_SER_EVENT = 0xF0, UI_SER_QUAL, UI_SER_VALUE, UI_SER_BASE, UI_SER_BURST, UI_SER_IDLE,  // Trigger, Type UART
    UI_I2C_SDA, UI_I2C_EVENT, UI_I2C_ADDR, UI_I2C_DIR, UI_I2C_QUAL, UI_I2C_DATA, UI_I2C_BYTE, UI_I2C_ACK,  // and I2C
};

// Acquire's rows for the gateware in use, once at boot: what it lacks isn't shown
void ui_acq_offer(bool hires, bool average, bool segments);
// Display's the same way: Persistence, Clear display, Interpolation and Thin trace only where they can be (our gateware)
void ui_disp_offer(bool ours);
// Trigger out's page at the end of Trigger's rows and Gen among its sources (our gateware), once at boot
void ui_trigout_offer(bool on);
void ui_serial_offer(bool uart, bool i2c);  // UART and I2C (only with UART) among Type's choices, the same way
#define UI_I2C_ADDR_ANY 0x80  // Address's value past the last one: any
// Trigger's rows: stock's (Edge alone) unless KINDS (our gateware): then Type, the rows of KIND (scope.h's enum
// scope_trig_kind), Noise reject and Holdoff. Returns the rows; changes nothing when called again with the same pair.
#define UI_TRIG_KINDS 9
unsigned ui_trig_rows(bool kinds, unsigned kind);
extern const char *const ui_log_intervals[];  // Meter > Log interval: mlog.h's order
extern const char *const ui_decode_names[];  // Off, UART, I2C, SPI, RS-232, RS-485, LIN, CAN, Modbus, 1-Wire, MDIO, IR, WS2812 (decode_scpi.h's order)
#define UI_BAUD_N 12
extern const long ui_baud_rates[UI_BAUD_N];  // row i of the Baud choice: 0 = Auto, then 1200 ... 921600
#define UI_CAN_RATE_N 10
extern const long ui_can_rates[UI_CAN_RATE_N];  // CAN's Bit rate: 0 = Auto, then 10k ... 1M

// Choice lists (index = value), NULL-terminated
// 10mV ... 10kV, 1-2-5: range r (0 = 10 mV ... 9 = 10 V) with probe 10^p is entry r + 3p
extern const char *const ui_vdiv_names[];
extern const char *const ui_timebase_names[];  // 5ns ... 10s, 1-2-5: row i is timebase.c's index i
extern const char *const ui_coupling_names[];  // DC, AC (the trigger's, under stock's gateware)
extern const char *const ui_input_names[];     // DC, AC, GND (a channel's input)
extern const char *const ui_probe_names[];     // 1X, 10X, 100X, 1000X
extern const char *const ui_sweep_names[];     // Auto, Normal, Single
extern const char *const ui_warn_colours[];    // the meter's reading while warning: Default (unchanged), then seven colours
extern const uint8_t ui_warn_colour_ids[];     // their gfx colours (Default: 0, the reading's own)
extern const char *const ui_dbm_refs[];        // Meter > dBm: OFF, 50 ohm, 600 ohm (meterfmt_dbm_ohms' order)
extern const char *const ui_shape_names[];     // Sine, Square, Ramp, Pulse, Triangle, Arb (a library shape), Timed (the pulse by its times)
extern const char *const ui_avg_names[];       // 2x ... 32x: row i is 2^(i + 1) captures
extern const char *const ui_span_names[];      // Screen, Record (Measure > Span)
extern const char *const ui_scheme_names[];    // Standard, High contrast (System > Colours)

// Root: channels, trigger, timebase, acquire, measure, decode, display, reference, generator, system; the others open directly
extern const ui_page_t ui_settings_menu, ui_settings_nogen_menu;  // the second without the Generator row (no S)
extern const ui_page_t ui_ch1_menu, ui_ch2_menu, ui_measure_menu, ui_gen_menu, ui_reference_menu;
extern ui_page_t ui_trigger_menu;  // its rows follow ui_trig_rows
// F4's Analyze menu: cursors, measurements, decode, Auto Setup, Home view, trigger level 50 %, readouts
extern const ui_page_t ui_analyze_menu;
// The other screens' Settings: the meter's (Meter, System) and the shared System page (the generator opens it directly)
extern const ui_page_t ui_meter_settings, ui_system_menu;

#endif
