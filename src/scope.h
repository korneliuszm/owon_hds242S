// Oscilloscope through Owon's stock FPGA bitstream: CH1/CH2 front end, acquisition, trigger and run state.
// Evidence: docs/re/fpga-registers.md and the stock boot log out/firmware/swd-boot.log.
#ifndef SCOPE_H
#define SCOPE_H

#include <stdbool.h>
#include <stdint.h>

#include "ilv.h"

enum scope_state { SCOPE_STOP, SCOPE_AUTO, SCOPE_TRIG, SCOPE_READY };
enum scope_sweep { SCOPE_SWEEP_AUTO, SCOPE_SWEEP_NORMAL, SCOPE_SWEEP_SINGLE };

// Bits in scope_info.fallbacks: values taken from what stock wrote on this unit instead of the record
enum {
    SCOPE_FB_RECORD = 1U << 0,  // front-end part of the record implausible: trims, position DACs, interleave
    SCOPE_FB_SHIFT = 1U << 1,   // trigger-delay table implausible: 22/23 and 24 are stock's values by column step
};

struct scope_info {
    enum scope_state state;
    uint16_t r3e, r3c;      // last reads of 0x3E (stopped) and 0x3C (triggered)
    int16_t max, min;       // regs 0x62, 0x63: CH1 maximum and minimum, counts
    uint32_t polls, trig_polls, forces;  // forces: scope_force_trigger calls
    uint32_t stops;  // captures that ended (Stop, a finished Single): a new stopped record each
    uint32_t singles;  // Single captures that finished by themselves (the FPGA stopped on a trigger)
    bool running;
    bool stopping;  // a Stop waits for the capture under way, which becomes the record (scope_run); state READY
    uint16_t timebase;      // timebase.h's: the list's index, or a fine one
    uint8_t range;          // CH1 range, 0 = 10 mV ... 9 = 10 V
    uint32_t fallbacks;
    uint32_t readouts, readout_timeouts, readout_wait_ms;  // screen readouts done, given up, last wait for 0x3B
    uint32_t setup_ms;  // board_millis() of the last full setup: a running acquisition started again then
};

enum scope_input { SCOPE_IN_DC, SCOPE_IN_AC, SCOPE_IN_GND };       // a channel's input coupling (reg 29)
enum scope_roll { SCOPE_ROLL_AUTO, SCOPE_ROLL_ON, SCOPE_ROLL_OFF };  // Timebase > Mode: Auto, Roll, Normal

struct scope_channel {
    bool on;
    uint8_t range;  // 0 = 10 mV ... 9 = 10 V per division: the analog one, the next coarser step of a fine V/div
    int16_t pos;    // rows, 25 per division: the OFFSET of stock's header, and the counts the samples are moved by
    uint16_t probe;  // 1, 10, 100 or 1000: software only, every voltage shown or replied is scaled by it
    uint8_t input;   // enum scope_input
    bool bwl;        // bandwidth limit (reg 2E; about 20 MHz, measured 2026-12-01)
    uint8_t rec_range;  // the stored record's range: the one at the stop while stopped (V/div changes rescale the view)
    int16_t rec_pos;    // and its position, which its samples hold: 0 V sits at this count
    // V/div in microvolts at the BNC (vdiv.h): `range`'s, or with Fine one between the steps, which only the display
    // gain makes. So rows go by `uv` (25 a division), every sample count by the range
    uint32_t uv, rec_uv;
};

// Trigger kinds, our gateware's TRG_MODE kinds 0-7 (docs/gateware-registers.md), I2C its kind 7 too; stock's has Edge only
enum scope_trig_kind {
    SCOPE_TK_EDGE, SCOPE_TK_PULSE, SCOPE_TK_RUNT, SCOPE_TK_WINDOW, SCOPE_TK_SLOPE, SCOPE_TK_TIMEOUT, SCOPE_TK_NTH,
    SCOPE_TK_SERIAL,  // UART (scope_can_serial)
    SCOPE_TK_I2C,     // scope_can_i2c
    SCOPE_TK_COUNT
};
static inline bool scope_kind_bus(unsigned k) { return k >= SCOPE_TK_SERIAL; }  // a serial line's: DC, no edge of its own
// The UART trigger: what it waits for, a data byte's comparison, and which frame after a silence (Keysight's 4000X)
enum scope_serial_event { SCOPE_SE_START, SCOPE_SE_STOP, SCOPE_SE_DATA, SCOPE_SE_PARITY, SCOPE_SE_FRAMING, SCOPE_SE_COUNT };
enum scope_serial_qual { SCOPE_SQ_EQUAL, SCOPE_SQ_NOT, SCOPE_SQ_GREATER, SCOPE_SQ_LESS, SCOPE_SQ_COUNT };  // TRG_COND's order
#define SCOPE_SER_BURST_MAX 4096U
#define SCOPE_SER_IDLE_US 1000U           // the default; 1 us to 10 s
#define SCOPE_SER_IDLE_US_MAX 10000000U
struct scope_serial {  // no padding: compared whole
    uint8_t event, qual, value;
    bool ascii;        // the value is shown as a character: the screen's only
    uint32_t burst;    // the Nth frame after a silence of idle_us, 0 any frame
    uint32_t idle_us;
};
struct scope_serial_line {  // its format, the decoder's (sertrig.c)
    uint32_t baud;     // 0: not known
    uint8_t bits, parity;  // 5-8; 0 none, 1 odd, 2 even
    bool inverted;     // the line idles low
};
// The I2C trigger: SDA on the decoder's channel (sertrig.c), SCL on the other. Events in TRG_SERIAL's order, types 1-6
enum scope_i2c_event { SCOPE_IE_START, SCOPE_IE_STOP, SCOPE_IE_RESTART, SCOPE_IE_ADDRESS, SCOPE_IE_DATA, SCOPE_IE_NACK, SCOPE_IE_COUNT };
enum scope_i2c_dir { SCOPE_ID_ANY, SCOPE_ID_READ, SCOPE_ID_WRITE, SCOPE_ID_COUNT };
enum scope_i2c_ack { SCOPE_IA_ANY, SCOPE_IA_ACK, SCOPE_IA_NACK, SCOPE_IA_COUNT };
#define SCOPE_I2C_BYTE_MAX 4096U
struct scope_i2c {  // zeros the defaults, no padding: compared whole. A mask's 0 bits don't matter, so 0 is any
    uint8_t event, dir, ack, qual;  // qual: enum scope_serial_qual, the last byte asked for's
    uint8_t addr, addr_mask;        // 7 bits
    uint8_t value, mask;            // a data byte
    uint8_t value2, mask2;          // the one after it, mask2 0 none: both in a row
    uint16_t nth;                   // the byte's place after the address, 0 any
};
// Whether it can trigger. Without a baud rate the gateware takes, the start bit's edge triggers in its place
enum scope_serial_state { SCOPE_SER_OK, SCOPE_SER_NO_BAUD, SCOPE_SER_FAST, SCOPE_SER_NO_PARITY, SCOPE_SER_STATES };
// A pulse width's or a slope's time t against the limits, strictly, as OpenOSC's TRIG:WHEN: t > lower, t < upper,
// between, outside, or any t. Greater is 0, the stored default.
enum scope_when {
    SCOPE_WHEN_GREATER, SCOPE_WHEN_LESS, SCOPE_WHEN_INSIDE, SCOPE_WHEN_OUTSIDE, SCOPE_WHEN_ANY, SCOPE_WHENS
};
// The edge, in our TRG_MODE's order. Either: our gateware's Edge and Runt, as Keysight's 4000X
enum scope_edge { SCOPE_EDGE_RISE, SCOPE_EDGE_FALL, SCOPE_EDGE_EITHER };
// Trigger coupling. All but DC compare the signal less its running mean, so the level is relative to that; LF reject's
// mean is the faster one, our gateware only. LF reject shares AC's level.
enum scope_trig_coupling { SCOPE_TC_DC, SCOPE_TC_AC, SCOPE_TC_LFREJ };
#define SCOPE_TRIG_NS_MIN 1U              // the limits' range, OpenOSC's (1 ns to 1 s); holdoff 0 (off) to 1 s
#define SCOPE_TRIG_NS_MAX 1000000000U
#define SCOPE_TRIG_LOW_NS 1000U           // the defaults, OpenOSC's: 1 us and 10 us
#define SCOPE_TRIG_UP_NS 10000U
#define SCOPE_TRIG_NTH_DEFAULT 2U         // the Nth edge: 1 to 65535
#define SCOPE_TRIG_NTH_MAX 65535U

struct scope_trigger {
    uint8_t source;  // 1 or 2
    enum scope_edge edge;  // falling also a pulse's or runt's negative polarity, window's exit, timeout's low
    enum scope_sweep sweep;
    int64_t level_uv;  // of the source channel, at the probe tip, in microvolts as stock keeps it; the coupling in use
    int level_mv;      // the same in whole mV
    enum scope_trig_coupling coupling;  // stock's reg 0x2F: 0 DC, 1 AC
    bool ac;           // the level is AC's (or LF reject's): not with UART and I2C, which are DC whatever the coupling
    enum scope_trig_kind kind;
    enum scope_when when;
    uint32_t low_ns, up_ns;  // the limits; Timeout's time and the Nth edge's idle time are the lower one
    uint32_t hold_ns;        // holdoff, 0 off
    uint16_t nth;
    int64_t level2_uv;       // the second level (runt, window, slope), as level_uv
    bool nrej;               // noise reject: a wider hysteresis, of every kind
    bool gen;                // the generator's cycle is the source: `source` and the level are the channel's kept ones
};

// FPGA measurement registers of one channel (fpga-registers.md, "Measurements and counters"), plus scaling
struct scope_meas {
    bool on;
    int16_t max, min;         // 62/63 (CH2 65/66), counts; ours: over every capture of the picture on screen
    uint16_t swing;           // one capture's max - min (ours: the last one's), what tells a signal from noise
    uint16_t vamp;            // B0 (B1)
    int32_t avg_sum, rms_sum;  // 68/69 (6A/6B), F4/F5 (F6/F7)
    int16_t periods, span;    // D4 (D5), DE (DF): whole periods and their span in samples (at rate_hz)
    uint8_t ctr_reads, ctr_group;  // the reads the pair was picked from and the agreeing group's size (ctrfilter.h); 0: none
    int16_t pw_sum, pw_n, nw_sum, nw_n, rt_sum, rt_n, ft_sum, ft_n;  // E0-E7 (E9-F0): sum and count pairs
    int16_t pos;              // channel position, counts
    uint32_t mv;              // V/div in mV at the probe tip
    double rate_hz;           // rate of the data the FPGA measures on: the sample rate times the interpolation (ours: 4 a column)
    uint16_t values;          // values per screen readout (600, or 300 at one sample per column)
    double scr_hz;            // frequency from the screen readout's period (screenfreq.h); 0: none seen
    uint32_t gate_cycles, gate_ticks;  // 41/42 and 45/46 (CH2 43/44, 47/48): whole cycles over 125 MHz ticks, any timebase
};
#define SCOPE_GATE_CLOCK_HZ 125e6
#define SCOPE_GATE_TIMEOUT 0x4000000U  // ticks when no cycle came: the gate gave up (2 cycles reported, 537 ms)

#define SCOPE_SCREEN_POINTS 600U       // values per channel in the screen readout (:DEBug:WAVe:SCReen<n>?)
// Stock polls 0x3B up to 1 s. 300 ms failed right after a V/div change at 1 ms/div (2026-11-29),
// so wait as stock does; the watchdog is fed while waiting.
#define SCOPE_READOUT_TIMEOUT_MS 1000U

void scope_init(void);       // after fpga_wait_ready and lcd_init: stock's boot order, then running in Auto
void scope_poll(void);       // every main-loop pass: 0x3E/0x3C reads and D6-D9, F2/F3 writes as stock's loop
bool scope_force_trigger(void);  // reg 30: a frame now without a trigger (Single then stops); false while stopped
// 0x2D; Run also rewrites the full acquisition setup, as stock does. A Stop during a capture that wrote over the shown
// record (ours, past half its ring) lets it finish (scope_info.stopping), even one still waiting for its trigger; a
// second Stop meanwhile stops at once
void scope_run(bool run);
void scope_stop_now(void);   // a Stop whose record isn't wanted (another screen): never waits for a capture
void scope_resume(bool run);  // back from the meter or generator: front ends, trigger, then run or stopped window
bool scope_set_range(int r);         // CH1 range index 0 (10 mV) to 9 (10 V); false outside
// Crossing 200 mV <-> 500 mV switches the attenuator relay as stock does: 0xAE/0x7F high, 100 ms (this call waits),
// 0x2A and 0x58, the pulse ended by scope_poll or scope_relay_poll 400 ms later
bool scope_set_range_ch(int ch, int r);
// Channel > Fine (Keysight's vernier), our gateware's (scope_can_fine): the arrows and CHAN<n>:SCAL take V/div between
// the steps. Off puts the nearest step back
bool scope_vdiv_vernier(int ch);
bool scope_set_vdiv_vernier(int ch, bool on);    // false: on under stock's gateware
bool scope_set_vdiv_uv(int ch, uint32_t uv);     // a step's or a vdiv_round() value; false if invalid or a fine one refused
uint32_t scope_vdiv_next(int ch, bool up);       // where an arrow goes: the next step, or the next fine one; the same at a limit
void scope_relay_poll(void);         // ends the relay pulse when its time is up; every pass, in every screen
void scope_relay_release(void);      // ends it now (before a hand-over to the loader)
bool scope_set_display(int ch, bool on);  // CH2 only: CH1 stays on
#define SCOPE_PROBE_DEFAULT 10  // both channels at boot and after Restore defaults (owner, 2026-11-30; 1X before)
bool scope_set_probe(int ch, int factor);  // 1, 10, 100 or 1000; no register changes (the level keeps its counts)
bool scope_set_input(int ch, enum scope_input in);  // DC, AC or GND (reg 29, 2 bits per channel); false if not one
bool scope_set_bwl(int ch, bool on);  // the bandwidth limit (reg 2E bit ch-1); false for no such channel
void scope_set_peak(bool on);  // Acquire > Mode: peak detect (reg 2B) or sample
bool scope_peak(void);
// Acquire > Mode: sample, peak detect, high resolution or averaging (the last two our gateware only: else false)
enum scope_acq { SCOPE_ACQ_SAMPLE, SCOPE_ACQ_PEAK, SCOPE_ACQ_HRES, SCOPE_ACQ_AVG };
bool scope_set_acq(enum scope_acq m);
enum scope_acq scope_acq(void);
bool scope_can_hires(void);
// Acquire > Averages: 2, 4, 8, 16 or 32 captures, 2^log2 of them; false for another, or where there is no averaging
#define SCOPE_AVG_LOG2 3U  // 8, the default
#define SCOPE_AVG_LOG2_MAX 5U
bool scope_can_average(void);
bool scope_set_averages(unsigned log2n);
unsigned scope_averages(void);  // log2
// Display > Persistence: the highest and lowest level each column has reached stay, dim, until a change moves the trace.
// Our gateware only, off while rolling; set returns false where there is none
bool scope_can_persist(void);
bool scope_set_persist(bool on);
bool scope_persist(void);
// Display > Interpolation: at a sample a column or less, the sin(x)/x curve through the samples (on, the default) or
// straight lines. Our gateware only, from FEATURES bit 9; set returns false without it
bool scope_can_sinc(void);
bool scope_set_sinc(bool on);
bool scope_sinc(void);
// Display > Thin trace: a pen of one pixel instead of three (off, the default). Our gateware only, from FEATURES bit 11;
// set returns false without it
bool scope_can_thin(void);
bool scope_set_thin(bool on);
bool scope_thin(void);
// Display > Clear display: drops what has added up on the screen (persistence, a picture kept after a Stop), the last
// capture stays. What else accumulates later (averages, statistics) is dropped here too. False where nothing does
bool scope_can_clear(void);
bool scope_clear_display(void);
// ACQ:MDEP: values a channel, one of scope_depth_value(). Ours: the format's longest by default (gateware-firmware.md
// "Record length"), a shorter one at the timebase's own rate. Stock's: 8000 only (set_depth false for others).
#define SCOPE_DEPTHS 5U
uint32_t scope_depth_value(unsigned i);
bool scope_set_depth(uint32_t values);
uint32_t scope_depth(void);
uint32_t scope_depth_format(void);  // of the record a read gets: stopped, the one shown; else the next capture's
uint32_t scope_depth_max(void);  // the backend's longest record, values a channel
uint32_t scope_depth_whole(bool running);  // the most the next capture's format holds (running: takes)
bool scope_can_depth(void);
bool scope_set_roll(enum scope_roll m);  // Auto from 100 ms/div (stock), Roll from 20 ms/div, Normal never; a full setup
enum scope_roll scope_roll_mode(void);
// Counts, within +-100 (4 div): stock's position writes. Stopped, the shown record moves (scope_can_zoom), else refused.
bool scope_set_pos(int ch, int counts);
#define SCOPE_POS_DEFAULT(ch) ((ch) == 2 ? -50 : 0)  // at power-on without settings: CH2 at -2 div, as stock's
void scope_pos_restore(int ch, int counts);  // the settings' (Restore defaults too): stopped as well, where stock's record stays put
// A channel's DC trigger level (uV at the BNC, whatever the source or coupling). A position change clamps it to +-4 div
// of the new position, so a caller that moves positions and puts them back saves and restores the levels too.
int32_t scope_level_dc_uv(int ch);
int32_t scope_level2_dc_uv(int ch);  // and Level 2's
void scope_level2_dc_restore(int ch, int32_t uv);
void scope_level_dc_restore(int ch, int32_t uv);  // after the position is back; writes the registers only if it moved
// Horizontal position h, columns (25 per div), + = trigger point left of centre (docs/internals.md "Horizontal position").
// Running: sets 15/17; stopped: pans the record; rolling: only stored; pending: it waits for Run.
// A stopped roll record has no trigger: there 0 is the screen's centre at the Stop, as far as the setting was off it.
bool scope_set_hoff(int32_t h);       // clamped to the limits; false if it was (the limit is kept, as stock)
bool scope_hoff_step(int32_t columns);  // by COLUMNS from the setting; false if nothing changed (limit, rolling)
int32_t scope_hoff(void);             // the horizontal position (TIM:OFFS? in columns): the setting, or while rolling the stored value
int32_t scope_hoff_setting(void);     // the setting at the timebase (settings record)
int32_t scope_hoff_shown(void);       // the offset of the window on screen: where the trigger marker belongs
bool scope_hoff_rolling(void);        // rolling: the offset is ignored
bool scope_hoff_pending(void);        // stopped and not yet on screen: it applies at Run
void scope_hoff_restore(int32_t h);   // the settings record's value, at boot
// Stopped, the shown record is drawn at the new timebase about the screen's centre (scope_can_zoom); else it applies at
// Run, the position with it. A timebase of timebase.h; false if invalid, or fine where scope_can_fine() isn't
bool scope_set_timebase(unsigned i);
bool scope_timebase_waits(void);     // ours: further in or out than the stopped record is drawn, so shown as it was taken
void scope_timebase_step(void);      // the next of the list (wrapping)
// Timebase > Fine (Keysight's vernier): the arrows and TIM:SCAL take timebases between the list's steps. Our gateware
// only; off puts the nearest step of the list back
bool scope_can_fine(void);
bool scope_vernier(void);
bool scope_set_vernier(bool on);     // false: on under stock's gateware
unsigned scope_timebase_next(bool up);  // where an arrow goes: the next step, or the next fine one; the same at a limit
bool scope_can_zoom(void);           // stopped with a record that follows the timebase and the positions (ours)
// The trigger point's place on the screen (Timebase > Trig point), the centre or a division in from either side: kept when the timebase
// changes running (a stopped zoom keeps the screen's middle), when only the rest of the position is a time. Positions
// still count from the centre.
enum scope_tref { SCOPE_TREF_LEFT, SCOPE_TREF_CENTER, SCOPE_TREF_RIGHT };
#define SCOPE_TREF_COLUMNS 125  // 5 of the 12 divisions from the centre: on a grid line
#define SCOPE_TREF_COLUMNS_OLD 120  // up to 0.26.0, 10 and 90 % of the screen: between two lines
void scope_set_tref(enum scope_tref r);  // also moves the trigger point there
enum scope_tref scope_tref(void);
void scope_hoff_home(void);              // the trigger point back to that place
void scope_trigger(struct scope_trigger *t);
bool scope_set_edge(enum scope_edge e);  // false: Either where the gateware or the trigger kind has none
bool scope_can_either(void);             // it has
bool scope_set_source(int ch);       // CH2 only while it is on
// The generator's cycle as the source, until scope_set_source: Edge and Nth edge only. trigout_source_gen() checks the rest
bool scope_set_source_gen(void);
bool scope_can_trgout(void);         // trigger out and that source: our gateware, FEATURES bit 8
void scope_trgout(uint16_t mode, uint16_t width);  // trigout.c's
void scope_set_sweep(enum scope_sweep s);  // also starts the acquisition, as stock does
void scope_choose_sweep(enum scope_sweep s);  // running, the same; stopped it waits for Run, the record kept
void scope_menu_sweep(enum scope_sweep s);    // the menu's: the same, but Auto or Normal after a finished Single starts it
void scope_set_trigger_mv(int mv);   // source channel, at the probe tip; whole counts, clamped to +-4 div on screen
void scope_set_trigger_uv(int64_t uv);  // the same in microvolts: a count is 0.4 mV at 10 mV/div
// Stock's 08041C6C: 0x2F and the levels. Each channel keeps one level per coupling; AC's excludes the position.
bool scope_set_coupling(enum scope_trig_coupling c);  // false: LF reject under stock's gateware
// The trigger kinds, their limits, the second level, holdoff and noise reject: our gateware only (false under stock's,
// which keeps Edge without them). Times in ns, SCOPE_TRIG_NS_MIN to _MAX (holdoff from 0); false outside.
bool scope_can_trig_kinds(void);
bool scope_set_trig_kind(enum scope_trig_kind k);
bool scope_set_trig_when(enum scope_when w);
bool scope_set_trig_time(bool upper, uint32_t ns);
bool scope_set_holdoff(uint32_t ns);
bool scope_set_nth(unsigned n);
bool scope_set_noise_reject(bool on);
bool scope_can_serial(void);              // the UART trigger: our gateware, FEATURES bit 10
void scope_serial(struct scope_serial *s);
bool scope_set_serial(const struct scope_serial *s);  // false: a value out of range, or none here
void scope_set_serial_line(const struct scope_serial_line *l);  // nothing is written where it is the same
enum scope_serial_state scope_serial_state(uint32_t *baud);  // of the settings, whatever the kind; baud: the line's
bool scope_can_i2c(void);                 // the I2C trigger: our gateware, FEATURES bit 13
void scope_i2c(struct scope_i2c *s);
bool scope_set_i2c(const struct scope_i2c *s);  // false: a value out of range, or none here
int scope_i2c_sda(void);                  // SDA's channel, SCL is on the other
void scope_set_i2c_sda(int ch);           // nothing is written where it is the same
bool scope_i2c_both(void);                // both channels are on: with one, its falling edge triggers meanwhile
// I2C as a user or a host chooses it: both levels to the middle of their lines' swings. False with a channel off
bool scope_pick_i2c(void);
bool scope_level_mid(int ch);             // a channel's DC level to the middle of its swing; false: no signal there
bool scope_set_trigger2_uv(int64_t uv);   // the second level, as scope_set_trigger_uv
int64_t scope_trig_level_round(int64_t uv);  // the level those keep of uv: whole counts within the screen
bool scope_trig_two_levels(void);         // the kind set uses the second level
bool scope_trig_kind_timed(enum scope_trig_kind k);  // pulse width and slope: the limits and TRIG:WHEN
uint32_t scope_trig_step_ns(void);        // the trigger's sample time at the timebase set: 4 interleaved, else 8
void scope_measure(int ch, struct scope_meas *m);
// Stock's screen readout: n values of CH1 or CH2 (n = SCOPE_SCREEN_POINTS) as 300 (max, min) pairs; -1 if the FPGA
// isn't ready in time. Where the FPGA gives one value per column (100 ns/div and faster) each is sent twice.
int scope_read_screen(int ch, int8_t *dst, unsigned n);
// Our gateware's reference slots, drawn over its traces below the frame (docs/gateware-registers.md "Reference
// slots"): how many (0 under stock's: the MCU draws every reference); slot S's column at screen x, rows top-bottom (cut
// to the grid; top > bottom draws none); the slots shown, bit s
unsigned scope_ref_slots(void);
void scope_ref_column(unsigned slot, int x, int top, int bottom);
void scope_ref_show(unsigned mask);
bool scope_trace_layer(void);  // the gateware's layer (LAYERS bit 1, its traces and slots) is shown
void scope_channel(int ch, struct scope_channel *c);
unsigned scope_range_count(void);
bool scope_range_settable(int r);
uint32_t scope_range_mv(int r);
const char *scope_range_name(int r);  // "500mV", "1V": as stock's header writes V/div
unsigned scope_timebase_count(void);
uint64_t scope_timebase_ns(unsigned i);  // timebase.h's, 5 ns ... 10 s
unsigned scope_timebase_applied(void);  // the timebase the FPGA runs (differs while stopped after a change)
double scope_timebase_rate_hz(unsigned i);  // a record's Sa/s as set now; stock's nominal (50 at 10 s)
const char *scope_timebase_name_of(unsigned i);
void scope_info(struct scope_info *s);
const char *scope_vdiv_name(void);
const char *scope_timebase_name(void);
int scope_trigger_mv(void);  // at the probe tip, whole mV
const char *scope_state_name(enum scope_state s);
// The first register writes of stock's backend (scope_hw_stock.c), (reg << 16) | value, in order, for reading over SWD
// (one word on the scope, 256 on the host); ours keeps none
const volatile uint32_t *scope_trace(uint32_t *count);

// Interleave trims of the 250 MS/s mode (ilv.h, docs/internals.md "Interleave correction"): the unit's residuals
// after stock's own B3/5A/D0 values. Set rewrites 5A and B3 for CH1's range, the position DACs when the zero trim of a channel's range changed,
// and D0 when it changed; false if invalid.
const struct ilv_cal *scope_ilv(void);
bool scope_set_ilv(const struct ilv_cal *c);  // also false for trims tagged with another unit
bool scope_ilv_foreign(const struct ilv_cal *c);  // tagged with another unit: not to be applied (settings.c)
uint32_t scope_unit_tag(void);  // this unit's 24-bit tag from its calibration record (the trims in use carry it)
// Position DAC units a count is worth at CH1's or CH2's range (regs 50/51; for Self calibration's zero trims)
float scope_dac_per_count(int ch, int range);

// For deepread.c and the decoders: the record and the screen's window into it
struct scope_window {
    int32_t start;     // deep-record sample at readout column 0: 0x1C + 0x22 + 7 x 0x1E - 5 (measured)
    uint32_t step;     // record samples per column (0x1E)
    uint32_t columns;  // 300 (where a column is under one sample, step and start don't map: col16 and start16 do)
    double rate_hz;    // record samples per second (stock's nominal rate)
    uint32_t len;      // record length (0x1A)
    bool roll;         // roll mode (100 ms/div and slower): the record's order is not known yet
    int32_t shift;     // the 0x22 part of start
    double trig;       // the trigger's record sample in the capture, as measured (not roll)
    uint32_t pre, post;  // the capture's pre- and post-trigger counts (0x15, 0x17)
    int16_t comp;      // and its fine trigger delay (0x24)
    // Ours, and stock's interpolated timebases (its trigger known to about half a sample):
    uint32_t col16;    // values a column, 1/65536 (0: step holds), and column 0's left edge in the record as read
    int64_t start16;
    bool peak;         // ours: the record holds (max, min) pairs, whatever mode is set now
    double col_s, trig_col;  // ours: seconds a readout column (0: not known), the column whose centre is the trigger
};
void scope_window(struct scope_window *w);  // of the acquisition the FPGA runs (the applied timebase)
// Where the screen's marks go, as the FPGA places the trace it draws (docs/gateware-firmware.md step 4)
struct scope_display {
    int32_t trig_x;      // the trigger point, pixels right of the grid's centre (x 160)
    float s_per_col;     // seconds a screen column, for the time cursors
    uint32_t map_len;    // the record map: record samples, 0 none (rolling)
    int32_t map_start, map_span;  // the screen's window over the record: its first sample (may lie outside), samples
    int32_t map_trig;    // the trigger's sample, < 0 none
    float rate_hz;       // the shown record's values a second (the top bar)
};
void scope_display(struct scope_display *d);
// After settings_init: the stored state is in. Ours then sets the attenuators, which hold their state through boot.
void scope_settled(void);
// After a full setup, the time by which a record begun after it is complete; 0 rolling (WAV: the lease's wait)
uint32_t scope_fresh_ms(void);
// Whether the FPGA still holds what the scope wrote (our gateware only; stock's is taken as OK). RESET: ours is up but
// lost it (the PLL's lock, a reset); WAIT: it doesn't answer; OTHER: another gateware answers
enum scope_fpga_state { SCOPE_FPGA_OK, SCOPE_FPGA_RESET, SCOPE_FPGA_WAIT, SCOPE_FPGA_OTHER };
enum scope_fpga_state scope_fpga(void);
void scope_down(void);     // nothing more to the FPGA until scope_restore; the settings and the run state are kept
void scope_restore(void);  // SCOPE_FPGA_RESET: everything written again, running as before; the record is gone
bool scope_own_trims(void);  // our gateware: its trims (scope_ilv) are its own, apart from those found under stock's
// Our gateware's generator group (OPEN bit 4) for gen.c: 1 when it was shut, -1 when it can't open (a build's mask,
// another map), else 0. NULL under stock's, which has none.
typedef int (*scope_group_fn)(bool open);
scope_group_fn scope_gen_group(void);
bool scope_redraw_needed(void);  // stopped, paused or waiting for a trigger: the FPGA must resample (0x11 = 1)
// Segments (our gateware, FEATURES bit 5): each trigger fills one of N parts of the record memory. Single fills them once
// and stops; Run keeps the newest N until a Stop. Not with averaging or roll: the last one chosen wins. Off at each start
#define SCOPE_SEGS 7U         // the choices of N, and the default's
#define SCOPE_SEGS_DEFAULT 3U
struct scope_segs {
    uint32_t total;  // triggers taken in the run, those gone from the ring too
    uint8_t n;       // of the record's run; 0: it has no segments
    uint8_t held, shown;  // complete ones; the one shown, 1 the oldest (0: running, or none)
    bool all;        // the others drawn behind it
};
bool scope_can_segments(void);
bool scope_segments_on(void);
bool scope_set_segments(bool on);  // false if refused; restarts the capture, as scope_set_acq
unsigned scope_segments_value(unsigned i);  // 2, 5, 10, 25, 50, 100, 200; 0 past them
unsigned scope_segments(void);     // the index of N
bool scope_set_segments_n(unsigned i);
void scope_segs(struct scope_segs *s);
bool scope_segment_show(unsigned i, bool all);  // stopped only: the record shown, measured, decoded and read from now on
bool scope_segment_time(unsigned i, int64_t *t64);  // its trigger's time after segment 1's, 1/64 ns
// Pause (true) a running acquisition for record reads, or end it (false): Stop's and Run's writes, the run state kept.
// False if nothing was done: also while scope_busy_ms or a Stop waits. Run, Stop, Resume, a sweep change and any other
// setting that restarts the capture end a pause.
bool scope_pause(bool on);
bool scope_paused(void);
// Ms until the capture under way, which wrote over the shown record, is complete (after its trigger: the post-trigger
// time left); 0 none (or done), UINT32_MAX armed past its time (Normal waiting for a trigger). A lease waits for it.
uint32_t scope_busy_ms(void);
bool scope_has_record(void);  // a record to show and read (ours: none from boot or a capture over it until one ends)
bool scope_can_autoset(void);  // the gateware's backend allows Auto Setup
bool scope_can_selfcal(void);  // and self calibration
void scope_deep_restore(void);   // after a deep read: running, a full setup; stopped, the screen's window

#endif
