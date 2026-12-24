// Self calibration (Settings > System > Self calibration, :SYSTem:TRIM): two steps that fill this unit's own trims
// (ilv.h) so it needs no stock calibration run (which must never be sent, AGENTS.md):
//  ZERO  with both inputs open: per range the position DAC trim that makes a 0 V input read 0 on CH1 and CH2;
//  IMAGE with Gen Out on CH1: per range the 5A trim that minimises the 250 MS/s interleave image.
// A stepped state machine polled from the main loop, hardware-free over the ops below (selfcal_hw.c has the real
// ones); host-tested on a model of the two ADC halves (tests/test_selfcal.c). docs/internals.md "Self calibration".
#ifndef SELFCAL_H
#define SELFCAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ilv.h"

#define SELFCAL_N 8000U            // samples of a record (deepread.h DEEP_LEN)
#define SELFCAL_TONE_HZ 31250.0    // the generator's sine: exactly one period in the record at 250 MS/s
#define SELFCAL_RATE_HZ 250e6      // one channel, 2 us/div and faster
#define SELFCAL_ZERO_RATE_HZ 50e3  // 10 ms/div: 8000 samples are 160 ms
#define SELFCAL_HUM_N 5000U        // the first 100 ms of it: a whole number of 50 Hz and of 60 Hz periods
#define SELFCAL_NO_LEVEL 0x7FFF    // level fields of a range that was not measured

enum selfcal_step { SELFCAL_ZERO, SELFCAL_IMAGE };
enum selfcal_state { SELFCAL_IDLE, SELFCAL_RUNNING, SELFCAL_DONE, SELFCAL_FAILED, SELFCAL_CANCELLED };
// How the last start ended, in OpenOSC's SYST:CAL:STAT? terms (BUSY: refused at the start)
enum selfcal_result {
    SELFCAL_R_NONE, SELFCAL_R_RUN, SELFCAL_R_COMPLETE, SELFCAL_R_CANCELLED, SELFCAL_R_BUSY, SELFCAL_R_INPUT,
    SELFCAL_R_TIMEOUT, SELFCAL_R_HARDWARE
};

// What the machine needs from the scope, the generator and the record read (selfcal_hw.c; a model in the tests)
struct selfcal_ops {
    void *ctx;
    // Save the settings the step changes and set it up (zero: CH2 on, positions 0, 10 ms/div, generator off; image:
    // CH2 off, positions 0, 2 us/div, the generator's sine at SELFCAL_TONE_HZ). False: refused, with the reason in WHY.
    bool (*begin)(void *ctx, enum selfcal_step step, char *why, size_t cap);
    void (*end)(void *ctx);  // everything back as it was, the generator off first; after every step, however it ended
    unsigned (*range_mv)(void *ctx, int r);
    const char *(*range_name)(void *ctx, int r);
    bool (*set_range)(void *ctx, int r);  // zero: both channels; image: CH1 (blocks 100 ms across 200 mV / 500 mV)
    bool (*ready)(void *ctx);             // false while the record buffer is lent to a reply
    const int8_t *(*read)(void *ctx, int ch);  // SELFCAL_N samples, valid until the next read; NULL: none
    const struct ilv_cal *(*trims)(void *ctx);
    bool (*set_trims)(void *ctx, const struct ilv_cal *t);  // live at once
    float (*dac_per_count)(void *ctx, int ch, int r);
    bool (*gen_amp)(void *ctx, int mv);  // the sine's amplitude (Vpp; the image step sets High-Z), output on
    uint32_t (*settle)(void *ctx, uint32_t ms);  // MS, or longer where a record begun after a change takes longer
};

// One range's outcome; the trims themselves are in the settings (ilv.h)
struct selfcal_range {
    int16_t zero[2];       // the position DAC trims found (CH1, CH2)
    int16_t left_cc[2];    // the reading left after it, hundredths of a count
    uint8_t noise_pp[2];   // peak-peak counts of the quiet input
    int8_t d5a;
    int16_t db_before, db_after;  // image level at d5a 0 and at the trim, tenths of dB below the tone (negative)
    uint8_t flags;
};
enum { SCR_ZERO = 1, SCR_IMAGE = 2, SCR_COPIED = 4, SCR_LIMIT = 8 };  // measured, measured, from a neighbour, at the limit

struct selfcal_report {
    struct selfcal_range r[ILV_RANGES];
    bool zero_done, image_done;
};

// The analysis of one record, on its own (tests)
struct selfcal_rec {
    float mean;      // of all samples
    float mean100;   // of the first 100 ms (SELFCAL_HUM_N): hum from either mains averages out in it
    int16_t pp;
    bool clip;       // a sample at the converter's end
    float amp;       // the tone's amplitude, counts
    double power;    // |image / tone|^2 at fs/2 - f and f: the image, as a share of the tone's power
};
void selfcal_analyse(const int8_t *x, struct selfcal_rec *r);
int selfcal_tenth_db(double power);  // 10 log10, tenths of a dB, without libm

void selfcal_init(const struct selfcal_ops *ops);
bool selfcal_start(enum selfcal_step step, uint32_t now);  // false: busy or refused (message())
void selfcal_cancel(void);                                  // trims and every setting back as before
bool selfcal_poll(uint32_t now);                            // call about every 20 ms; true once, when it has ended
bool selfcal_active(void);
enum selfcal_state selfcal_state(void);
enum selfcal_result selfcal_result(void);
uint32_t selfcal_runs(void);  // starts since power-on (the menu's and refused ones included)
enum selfcal_step selfcal_step_now(void);
int selfcal_progress(void);       // permille while active
const char *selfcal_title(void);  // "Zero offset 3/10" for the progress box
const char *selfcal_message(void);  // why it stopped, or what it did; lines split by '\n'
const struct selfcal_report *selfcal_report(void);
// The offset in microvolts at the BNC that a zero trim of DAC units removes (what stock's registers read at 0 V)
long selfcal_offset_uv(int dac, float dac_per_count, unsigned range_mv);
void selfcal_reset_trims(void);   // zero trims and 5A trims back to zero (stock's registers); B3 and D0 are left

#endif
