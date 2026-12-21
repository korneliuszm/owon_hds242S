// Signal generator: the FPGA's DDS (125 MHz, 48-bit phase step, 8192-entry 14-bit table) and output switch.
// Amplitude, offset and frequency go through the unit's calibration (cal.c), as stock's 0801E554.
#ifndef GEN_H
#define GEN_H

#include <stdbool.h>
#include <stdint.h>

// Sine 30 MHz (stock 10; 25 MHz on the HDS25S until 2026-12-21): the top of the unit's own flatness record (cal.c), which
// holds a 30 MHz point on this board; the HDS25S bench: -1.6 dB at 25 MHz, spurs under -36 dB (Tools-Bench hds25s/results/bandwidth.md).
// Square and pulse 10 MHz (stock 5; edges 10-12 ns there), ramp and the library 1 MHz as stock's ramp (gen_freq_max).
#define GEN_FREQ_MAX_HZ 30e6
#define GEN_FREQ_DEBUG_MAX_HZ 50e6  // :DEBug:GEN:FREQuency only: past 35 MHz it is no longer a sine
#define GEN_AMP_MIN_MV 10
#define GEN_AMP_MAX_MV 5000   // the record's last calibrated point (5 Vpp, High-Z)
#define GEN_OFFSET_MAX_MV 2500

// Values up to GEN_PULSE are the FPGA engine numbers; GEN_ARB is a library shape (genwave.h) or the host's table
// (genuser.h) on the table engine
enum gen_shape { GEN_SINE, GEN_SQUARE, GEN_RAMP, GEN_PULSE, GEN_ARB };

void gen_init(void);              // checks the record; the output stays off
bool gen_present(void);           // false on a model without the S (model.h): the output never goes on
bool gen_shape(enum gen_shape s); // load a shape and its settings, then output on
bool gen_load(enum gen_shape s, bool out);  // the same with the output left on or off (generator screen)
bool gen_select_shape(enum gen_shape s);    // the output as it is; before the first load only noted (settings.c)
enum gen_shape gen_shape_now(void);
bool gen_set_symmetry(int pct);   // ramp: percent of the period spent rising, 0-100 (stock's default 100)
int gen_symmetry(void);
bool gen_uart(const char *text, long baud);  // ours: 8N1 frames of text (1-64 bytes) as a decode test source
bool gen_set_duty(int pct);       // pulse: high time in percent, 1-99 (stock's :FUNCtion:DTYCycle)
int gen_duty(void);
bool gen_set_arb(int w);          // the library shape GEN_ARB plays (enum genwave); false for an unknown one
int gen_arb(void);
// GEN_ARB plays the host's table (genuser.h) instead: false while none is loaded. gen_set_arb goes back to the library.
// Not saved: after a power-up GEN_ARB plays the saved library shape.
bool gen_set_user(void);
bool gen_user(void);
void gen_user_loaded(void);       // a new table was taken: GEN_ARB plays it (at once if it is playing)
bool gen_set_srate(double sps);   // the table's sample rate, whole S/s within genuser.h's limits; not saved
uint32_t gen_srate(void);
double gen_out_freq(void);        // what the output repeats at: the table's rate / points, else gen_freq()
bool gen_set_out_freq(double hz); // the table playing: the rate that repeats it at HZ (rounded); else gen_set_freq
double gen_freq_max(enum gen_shape s);  // the shape's limit in Hz
bool gen_set_freq(double hz);     // false outside (0, the shape's limit]
double gen_freq_clamp(double hz); // hz within the current shape's limit (menus)
bool gen_set_amplitude(long mv);  // Vpp at the load; false outside the limits or with a fallback record
bool gen_set_offset(long mv);     // at the load
// The load the figures are at: 0 High-Z or 50 ohm (Gen Out is a 50 ohm source: at 50 ohm the open-circuit output is
// twice the figures, so the limits halve). False for another value, or a load with a fallback record.
bool gen_set_load(unsigned ohm);
unsigned gen_load_ohm(void);
long gen_amp_max_mv(void);        // GEN_AMP_MAX_MV and GEN_OFFSET_MAX_MV at the load
long gen_offset_max_mv(void);
void gen_output(bool on);         // loads the sine first if it isn't
bool gen_is_on(void);
bool gen_levels_fixed(void);      // fallback record: amplitude and offset stay at 1 Vpp, 0 V
double gen_freq(void);
bool gen_debug_freq(double hz);   // sine only, up to 50 MHz, not saved; false for another shape or nothing loaded
double gen_debug_freq_now(void);  // the override in Hz, 0 when none
long gen_amplitude_mv(void);
long gen_offset_mv(void);

#endif
