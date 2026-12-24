// Signal generator: the FPGA's DDS (125 MHz, 48-bit phase step, 8192-entry 14-bit table) and output switch.
// Amplitude, offset and frequency go through the unit's calibration (cal.c), as stock's 0801E554.
#ifndef GEN_H
#define GEN_H

#include <stdbool.h>
#include <stdint.h>

#include "gentime.h"

// One limit for every shape (owner, 2026-12-21). The sine (stock 10): -1.6 dB there on the HDS25S, spurs under -36 dB
// (Tools-Bench hds25s/results/bandwidth.md). The others are far from their shape that high: 5 DAC samples a period,
// edges 10-20 ns.
#define GEN_FREQ_MAX_HZ 25e6
#define GEN_FREQ_DEBUG_MAX_HZ 50e6  // :DEBug:GEN:FREQuency only: past 35 MHz it is no longer a sine
#define GEN_AMP_MIN_MV 10
#define GEN_AMP_MAX_MV 5000   // the record's last calibrated point (5 Vpp, High-Z)
#define GEN_OFFSET_MAX_MV 2500

// Values up to GEN_PULSE are the FPGA engine numbers; GEN_ARB is a library shape (genwave.h) or the host's table
// (genuser.h) on the table engine
// GEN_TRI is the ramp engine at 50 %, whatever the ramp's own symmetry (2026-12-14: OpenOSC's SOUR:FUNC TRI)
// GEN_TIMED is a pulse given by its high and its low time (gen_set_time) on the square's engine, which holds each level
// for a 48-bit count of 8 ns: exact at any ratio, where the table's pulse has 8192 steps a period
enum gen_shape { GEN_SINE, GEN_SQUARE, GEN_RAMP, GEN_PULSE, GEN_TRI, GEN_ARB, GEN_TIMED, GEN_SHAPES };

// Our gateware's generator group (scope_gen_group), opened by gen_init and kept open; before gen_init. NULL: none.
void gen_set_group(int (*group)(bool open));
void gen_init(void);              // checks the record; the output stays off
bool gen_present(void);           // false on a model without the S (model.h): the output never goes on
bool gen_can_play(void);  // present, and its group opens (our gateware: a bench build's mask, another map)
// Our gateware lost its registers: the output counts as off, the settings kept, nothing written. True if it was on
bool gen_lost(void);
void gen_recover(void);  // it answers again: off and at 0 V
bool gen_shape(enum gen_shape s); // load a shape and its settings, then output on
bool gen_load(enum gen_shape s, bool out);  // the same with the output left on or off (generator screen)
bool gen_select_shape(enum gen_shape s);    // the output as it is; before the first load only noted (settings.c)
enum gen_shape gen_shape_now(void);
bool gen_set_symmetry(int pct);   // ramp: percent of the period spent rising, 0-100 (stock's default 100)
int gen_symmetry(void);
bool gen_uart(const char *text, long baud);  // ours: 8N1 frames of text (1-64 bytes) as a decode test source
bool gen_set_duty(int pct);       // pulse: high time in percent, 1-99 (stock's :FUNCtion:DTYCycle)
int gen_duty(void);
// The timed pulse's high or low time; false for one gentime_ok refuses. While it plays, a new time counts from the next
// edge; a shorter one in place of more than a second brings that edge at once.
bool gen_set_time(bool high, struct gentime t);
struct gentime gen_time(bool high);
bool gen_set_arb(int w);          // the library shape GEN_ARB plays (enum genwave); false for an unknown one
int gen_arb(void);
// GEN_ARB plays the host's table (genuser.h) instead: false while none is loaded. gen_set_arb goes back to the library.
// Not saved: after a power-up GEN_ARB plays the saved library shape.
bool gen_set_user(void);
bool gen_user(void);
void gen_user_loaded(void);       // a new table was taken: GEN_ARB plays it (at once if it is playing)
bool gen_set_srate(double sps);   // the table's sample rate, whole S/s within genuser.h's limits; not saved
uint32_t gen_srate(void);
double gen_out_freq(void);        // what the output repeats at: the table's rate / points, the timed pulse's times, else gen_freq()
bool gen_set_out_freq(double hz); // the table playing: the rate that repeats it at HZ (rounded); else gen_set_freq
double gen_freq_max(enum gen_shape s);  // the shape's limit in Hz
bool gen_set_freq(double hz);     // false outside (0, the shape's limit]; the timed pulse has none: kept for the others
double gen_freq_clamp(double hz); // hz within the current shape's limit (menus)
bool gen_set_amplitude(long mv);  // Vpp at the load; false outside the limits or with a fallback record
bool gen_set_offset(long mv);     // at the load
// The load the figures are at: 0 High-Z or 50 ohm (Gen Out is a 50 ohm source: at 50 ohm the open-circuit output is
// twice the figures, so the limits halve). False for another value, or a load with a fallback record.
bool gen_set_load(unsigned ohm);
unsigned gen_load_ohm(void);
long gen_amp_max_mv(void);        // GEN_AMP_MAX_MV and GEN_OFFSET_MAX_MV at the load
long gen_offset_max_mv(void);
// Gen Out lent to the trigger's pulse (trigout.c, our gateware's engine 5), 0 V to mv: only while the output is off, which
// it stays; gen_output then switches the pulse. The settings change as ever but are written only once given back (mv 0),
// which is at the end of its ramp down: until then gen_output and gen_is_on are about the generator that follows
bool gen_can_lend(void);          // false without the generator or its calibration
bool gen_lend(int mv);
int gen_lent(void);               // mv, 0 not lent
bool gen_ramping(void);           // the pulse's level on its way up (some 2 s) or down (0.7 s), by gen_poll
void gen_poll(void);              // every main-loop pass
void gen_wait(void);              // the ramp's end waited for, bounded: before a power-off or a hand-over
void gen_output(bool on);         // loads the sine first if it isn't
bool gen_is_on(void);             // as last asked for, a ramp under way or not
bool gen_levels_fixed(void);      // fallback record: amplitude and offset stay at 1 Vpp, 0 V
double gen_freq(void);
bool gen_debug_freq(double hz);   // sine only, up to 50 MHz, not saved; false for another shape or nothing loaded
double gen_debug_freq_now(void);  // the override in Hz, 0 when none
long gen_amplitude_mv(void);
long gen_offset_mv(void);

#endif
