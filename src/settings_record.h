// The settings record kept over power-off: its struct, version and block table (settings.c collects, applies and
// writes it). Hardware-free, so the host test loads a record through the real table (tests/test_record.c).
#ifndef SETTINGS_RECORD_H
#define SETTINGS_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "gentime.h"
#include "ilv.h"
#include "settings_log.h"

#define SETTINGS_VERSION 1  // change it whenever struct settings changes: older records then give defaults

// Our gateware's trigger kinds (2026-12-19): zeros are the defaults, Edge, Greater, 1 us and 10 us, the 2nd edge, no
// holdoff, level 2 at 0 V. Stock's gateware keeps the block as stored (settings_trig_valid; settings.c)
struct settings_trig {
    uint8_t kind, when;        // enum scope_trig_kind, scope_when
    uint16_t nth;              // 0: SCOPE_TRIG_NTH_DEFAULT
    uint32_t low_ns, up_ns;    // 0: SCOPE_TRIG_LOW_NS, SCOPE_TRIG_UP_NS
    uint32_t hold_ns;          // 0: off
    int16_t level2;            // counts of the source's V/div at its probe tip, as trig_mv's (within +-100)
    uint8_t check;             // settings_trig_seal's: 0 with every field zero
    uint8_t more, more_check;  // SETTINGS_T_*, settings_trig_more()'s: spare bytes before 2026-12-20, zero
    // Spare and zero until 2026-12-21, any content accepted: while the source has a fine V/div, trig_mv's and level2's
    // levels in counts of its range (within +-100), as `ch1_range`'s step may not reach them
    int8_t range_level, range_level2;
    uint8_t spare;             // zero, any content accepted: for a later field of this block
};

// Self calibration's trims found under our gateware (2026-12-19), apart from stock's (`ilv`): neither is ever applied
// under the other. Zeros are no trims; unit: the tag of the unit they were found on (ilv.h). No D0: ours has none
struct settings_own_trims {
    struct ilv_trim r[ILV_RANGES];
    uint8_t unit[3];
    uint8_t check;             // settings_set_own_trims's: 0 with every byte zero
};

// Fields since 2026-12-21, past the 256 bytes older records end at; zeros are the defaults. The check covers every byte,
// the spare ones too, and a value a build doesn't know takes that field's default alone: a later build can put new
// fields and choices in here without a new block
struct settings_ext {
    int32_t clamp_factor;      // Meter > Current clamp: hundredths of a mV per A, 0 the default (meterclamp.h)
    int32_t alarm_high, alarm_low;  // Meter > Limit alarm: thousandths of its unit (meteralarm.h)
    uint8_t alarm_mode, alarm_unit;
    uint8_t dim_more;          // System > Dim after past the core's four: 1 10 min, 2 30 min; settings_dim()
    // Spare until 2026-12-22, zero: CH1's and CH2's vertical positions in counts (25 a division) from their defaults,
    // modulo 256: settings_pos()
    uint8_t pos[2];
    uint8_t spare0;            // zero
    // The trigger's levels past 4 divisions from 0 V (a trace moved off the middle), in counts of the source's range; 0:
    // within them, so trig_mv, level2 or their range_ fields hold it. Those hold the 4 divisions for older builds
    int16_t level, level2;     // settings_far_level()
    uint8_t spare[9];          // zero
    uint8_t check;             // settings_ext_seal's: 0 with every byte zero
};

// The UART trigger (2026-12-23), a block of its own under settings_ext's rules: zeros are the defaults. settings_trig.kind
// holds Edge while it is the kind, as older builds refuse a block with a kind they don't know
struct settings_serial {
    uint32_t idle_us;          // 0: the default, 1 ms
    uint16_t burst;            // 0: off
    uint8_t on;                // 1: UART is the trigger's type
    uint8_t event;             // 0: Data, else 1 + enum scope_serial_event
    uint8_t qual, value, ascii;
    uint8_t ac;                // 1: Coupling AC or LF reject, set aside while `on` (trig_ac is then 0, as the level is DC's)
    uint8_t spare[11];         // zero
    uint8_t check;             // settings_serial_seal's
};

// The generator's timed pulse (2026-12-24), zeros the defaults
struct settings_timed {
    uint32_t high, low;  // gentime.h's thousandths, its unit in bits 24-25; 0: the default
    uint8_t on;          // 1: it is the shape while gen_shape holds the pulse, which older builds play
    uint8_t check;       // settings_set_timed's
    // Zero until 2026-12-24, any content accepted: Display > Thin trace, 1 on, anything else off. Upstream keeps it at
    // offset 251, where our records hold Decode > Show as Dec (spare_e)
    uint8_t thin;
    uint8_t spare[5];    // zero, any content accepted: for later fields of this block
};
#define SETTINGS_TIMED_HIGH ((struct gentime){1000, GENTIME_MS})  // 1 ms in every 10
#define SETTINGS_TIMED_LOW ((struct gentime){9000, GENTIME_MS})

// The I2C trigger, in a block of its own the same way: struct scope_i2c's values, whose zeros are its defaults
struct settings_i2c {
    uint8_t on, ac;            // as settings_serial's
    uint8_t event, dir, ack, qual, addr, addr_mask, value, mask, value2, mask2;
    uint16_t nth;
    uint8_t sda;               // 0 CH1, 1 CH2
    uint8_t spare;             // zero
    int32_t other;             // while `on`: the level of the channel that isn't trig_source, DC, counts of its range
    uint8_t spare2[3];
    uint8_t check;
};

// Laid out without padding, so two copies compare with memcmp
struct settings {
    double gen_freq_hz;
    int32_t gen_amp_mv, gen_offset_mv;
    uint32_t dec_baud;       // 0: detect
    int16_t trig_mv;         // of the trigger source: counts (settings_level.h), or mV in older records
    uint16_t meas_on;        // scope_ui.c's panel items, bit = row, rows 0-8 (written so; 0.7 records may hold 9-10)
    uint8_t boot_mode;       // enum app_mode: the screen last shown
    uint8_t timebase;        // timebase.c's index (a fine one's nearest: tb_fine); up to 34 (1000 s) from 0.10, loaded as the slowest now there
    uint8_t ch1_range, ch2_range;  // 0 = 10 mV ... 9 = 10 V per division (a fine one's nearest: vdiv)
    uint8_t ch2_on, trig_source, trig_falling, trig_sweep;
    uint8_t meas_ch, readouts, brightness, dim;
    uint8_t autooff, meter_func, gen_shape, gen_duty;
    uint8_t gen_symmetry, dec_proto, dec_source, trig_ac;  // trig_ac: a spare byte, 0 (DC) before
    int32_t hoff;            // horizontal position in columns at `timebase`; the spare bytes' place, 0 before
    struct ilv_cal ilv;      // this unit's interleave trims: kept over Restore defaults; a 48-byte record reads as zero
    uint8_t meas_both;       // Measure > Source Both (2026-12-02); was a spare byte written as zero, so 0 is one panel
    uint8_t spare_tc[4];     // the thermocouple's settings until 2026-12-01: [0-1] settings_arb, [2-3] settings_more
    uint8_t refs_more, refs, refs_check;  // the thermocouple's last three bytes until then: settings_refs() reads them
    uint8_t trend_span;      // the meter's trend span, meterfmt.h METER_SPAN_*; a 120-byte record gets the default
    uint8_t probe[2];        // CH1, CH2: 1 + index of 1X, 10X, 100X, 1000X; 0 (older records) is the default, 10X
    uint8_t input[2];        // CH1, CH2: enum scope_input; the spare bytes' place, 0 (DC) in older records
    uint8_t flags;           // SETTINGS_F_*: 0 in older records (no limit, grid shown, no beep)
    uint8_t disp;            // SETTINGS_D_*: 0 in older records (screen span; persistence off)
    uint8_t meas_more;       // panel items from row 9 on (Counter, Duty), apart from meas_on so 0.6 keeps the record
    // Offset 128 (2026-12-04, with SLOG_MAX 256): the meter's voltage warning; zeros are the defaults
    uint8_t hv_off;          // 1: the warning off
    uint8_t hv_dc, hv_ac;    // thresholds in volts, 10-250; 0: the default (METER_HV_DC, METER_HV_AC)
    uint8_t hv_colour;       // the reading's colour while warning: ui_warn_colours' index, 0 red
    uint8_t meter_dbm;       // Meter > dBm (2026-12-05): 0 off; past METER_DBM_REFS reads as off, outside the block's check
                             // (an unreleased 2026-12-05 build kept its digit font here: 1 Segment, now 50 ohm dBm)
    uint8_t meter_diode;     // Meter > Diode beep (2026-12-07): 1 on; anything else off, outside the block's check
    uint8_t dec_ext, dec_ext_check;  // settings_dec_proto() (2026-12-10); spare before, zero, any content accepted
    // Offset 136 (2026-12-18): the acquisition only our gateware offers, a block of its own; zeros are the defaults
    uint8_t acq_ext;         // SETTINGS_A_*: the record length's code, high resolution; settings_acq()
    uint8_t acq_check;       // acq_ext ^ SETTINGS_A_CHECK, or 0 with it
    uint8_t persist;         // Display > Persistence: 1 infinite, anything else off (other lengths may come)
    uint8_t avg;             // SETTINGS_V_*: averaging, spare until 2026-12-20; settings_avg()
    uint8_t segs;            // Acquire > Segments' number, spare until 2026-12-20; settings_segs()
    // Spare and zero until 2026-12-21, any content accepted: Channel > Fine and a fine V/div, 12 bits a channel, CH1's
    // low (vdiv.h's code; 0 off); a value counts only where ch1_range or ch2_range is its nearest step
    uint8_t vdiv[3];
    struct settings_trig trig;  // offset 144 (2026-12-19): our gateware's trigger kinds, a block of its own
    struct settings_own_trims own;  // offset 168 (2026-12-19): our gateware's trims, a block of its own
    // Offset 232 (2026-12-20): Meter > 4-20mA loop, meterloop.h's struct, a block of its own; zeros are the defaults
    int32_t loop_low, loop_high;    // tenths at the span's bottom, and at 20 mA less SETTINGS_LOOP_HIGH
    uint8_t loop_unit, loop_flags;  // meterloop.h's unit index and METERLOOP_F_*
    uint8_t spare_loop[6];          // zero, any content accepted: for later fields of this block
    // Offset 248 (2026-12-14, here since 2026-12-20): switches, a block of its own; zeros are the defaults
    uint8_t gen_tri;         // 1: Triangle is the shape while gen_shape holds the ramp, which older builds play
    uint8_t dec_ascii;       // 1: Decode > Format ASCII
    // Zero and any content accepted until 2026-12-21: Display > Interpolation, 1 Linear, anything else Sinc
    uint8_t interp;
    uint8_t spare_e;         // 1: Decode > Show as Dec; else zero (any content accepted)
    // Offset 252 (2026-12-17, here since 2026-12-20): Timebase > Trig point, a block of its own; zeros are the defaults.
    // It ends at 256, the most 0.19.0 read: it skips what this build writes as damaged (learnings.md)
    uint8_t tref;            // 0 the centre, else 1 + enum scope_tref
    // Spare and zero until 2026-12-21, any content accepted: Timebase > Fine (1 on, else off), and the fine timebase
    // (timebase.h, low byte first; 0 none, so `timebase` holds it; used only where `timebase` is its nearest step)
    uint8_t vernier;
    uint8_t tb_fine[2];
    struct settings_ext ext;  // offset 256 (2026-12-21); 0.20.0 to 0.21.1 leave it out and load all before it
    struct settings_serial ser;  // offset 288 (2026-12-23)
    struct settings_timed timed;  // offset 312 (2026-12-24)
    struct settings_i2c i2c;     // offset 328 (2026-12-26; upstream 0.26.0 keeps it at 312)
};
#define SETTINGS_MEAS_CORE 9U  // panel rows meas_on keeps: 0.6 refuses a record with more
#define SETTINGS_METER_FUNC_TEMP 13U  // the removed thermocouple function: a record with it starts in DC V
#define SETTINGS_F_BWL1 0x01U     // CH1 bandwidth limit
#define SETTINGS_F_BWL2 0x02U
#define SETTINGS_F_NO_GRID 0x04U  // Display > Grid off
#define SETTINGS_F_BEEP 0x08U     // System > Key beep
#define SETTINGS_F_ROLL_SHIFT 4U  // bits 4-5: enum scope_roll (0 Auto in older records)
#define SETTINGS_F_ROLL_MASK 0x30U
#define SETTINGS_F_PEAK 0x40U     // Acquire > Mode Peak
#define SETTINGS_F_ALL 0x7FU
#define SETTINGS_D_WAKE_MASK 0x03U     // System > Wake on: enum wake_on (bits 0-2 were an older Persistence's, never stored)
#define SETTINGS_D_SPAN_RECORD 0x08U   // Measure > Span: Record
#define SETTINGS_D_ALL 0x0BU
#define SETTINGS_V1_LEN 48U   // the record before `ilv`: same VERSION, same first 48 bytes
#define SETTINGS_TIMEBASES_STORED 35U  // indices a record may hold: 0.10's list ran to 1000 s/div
#define SETTINGS_V1B_LEN 112U // the record before `tc`: the same first 112 bytes
#define SETTINGS_V1C_LEN 120U // the record before `trend_span`: the same first 120 bytes
#define SETTINGS_V1D_LEN 128U // the record before `hv_off`: the most older builds read (their SLOG_MAX)
#define SETTINGS_V1E_LEN 136U // the record before `acq_ext`: 0.19.0's
#define SETTINGS_V1F_LEN 144U // the record before `trig`
#define SETTINGS_V1G_LEN 168U // the record before `own`
#define SETTINGS_V1H_LEN 232U // the record before `loop_low`
#define SETTINGS_V1I_LEN 248U // the record before `gen_tri`
#define SETTINGS_V1J_LEN 252U // the record before `tref`
#define SETTINGS_V1K_LEN 256U // the record before `ext`: 0.20.0's to 0.21.1's
#define SETTINGS_V1L_LEN 288U // the record before `ser`
#define SETTINGS_V1M_LEN 312U // the record before `timed`
#define SETTINGS_V1N_LEN 328U // the record before `i2c` (ours; upstream's 0.26.0 has i2c at 312)
#define SETTINGS_LOOP_HIGH 1000  // loop_high is kept less this, meterloop.h's default

// Our gateware's trims as scope.c takes them: none (false) if the block fails its check
bool settings_own_trims(const struct settings *s, struct ilv_cal *c);
void settings_set_own_trims(struct settings *s, const struct ilv_cal *c);

// The block at 256: its check right (zeros pass); seal writes the check
int settings_pos(const struct settings *s, int ch);  // the default for one off the screen
void settings_set_pos(struct settings *s, int ch, int counts);
int64_t settings_far_level(int16_t v, long tip_range_mv, int64_t within_uv);  // ext.level's or level2's uV, else WITHIN_UV
bool settings_ext_valid(const struct settings_ext *e);
void settings_ext_seal(struct settings_ext *e);
struct scope_serial;
bool settings_serial(const struct settings_serial *b, struct scope_serial *v);  // its settings; true: UART is the type
void settings_set_serial(struct settings_serial *b, const struct scope_serial *v, bool on, bool ac);  // sealed
bool settings_timed(const struct settings_timed *b, struct gentime *high, struct gentime *low);  // true: it is the shape
void settings_set_timed(struct settings_timed *b, struct gentime high, struct gentime low, bool on);  // sealed
struct scope_i2c;
bool settings_i2c(const struct settings_i2c *b, struct scope_i2c *v);  // the same for I2C
void settings_set_i2c(struct settings_i2c *b, const struct scope_i2c *v, int sda, bool on, bool ac, int32_t other);
// Dim after's choice (powermgr.h). 0.20.0 to 0.21.1 refuse a whole record whose core `dim` is past 3 (5 min), so that
// stands for the longer ones, and dim_more counts only while it does: a choice an older build made wins
#define SETTINGS_DIMS_CORE 4U
unsigned settings_dim(const struct settings *s);
void settings_set_dim(struct settings *s, unsigned choice);
int32_t settings_clamp_factor(const struct settings *s);  // the default for a value out of range
void settings_set_clamp_factor(struct settings *s, int32_t factor);
struct meteralarm;
void settings_alarm(const struct settings *s, struct meteralarm *c);  // off, without limits, unless it holds together
void settings_set_alarm(struct settings *s, const struct meteralarm *c);

// The trigger block: fields in range and its check right (zeros pass); seal writes the check
bool settings_trig_valid(const struct settings_trig *t);
void settings_trig_seal(struct settings_trig *t);
// The block's switches with a check byte of their own, which a failed check turns all off
#define SETTINGS_T_NREJ 0x01U         // Trigger > Noise reject
#define SETTINGS_T_EITHER 0x02U       // Edge Either, with trig_falling 0 (older builds: rising)
#define SETTINGS_T_LFREJ 0x04U        // Coupling LF reject, with trig_ac 1 (older builds: AC)
#define SETTINGS_T_ALL 0x07U
uint8_t settings_trig_more(const struct settings_trig *t);
void settings_trig_set_more(struct settings_trig *t, uint8_t v);

// Acquire's settings under our gateware: bits 0-2 the length older builds' Record row set (0 8000, 1 4000, 2-4
// 16384-65536), kept, not applied; bit 3 High resolution (flags then say Sample, for older builds). 0: check failed.
#define SETTINGS_A_DEPTH 0x07U
#define SETTINGS_A_DEPTHS 5U
#define SETTINGS_A_HRES 0x08U
uint8_t settings_acq(const struct settings *s);
void settings_set_acq(struct settings *s, uint8_t v);
// The byte to store: `running`'s Hi-res with `stored`'s length, left for an older build that uses it, and while
// hres_kept (stock's gateware can't take it) `stored`'s Hi-res (provisional, 2026-12-18: to confirm)
uint8_t settings_acq_keep(uint8_t running, uint8_t stored, bool hres_kept);

// Acquire > Averages: log2 N, 0 the default (8), and whether Average is the mode (an older build then shows Sample)
#define SETTINGS_V_LOG2 0x07U
#define SETTINGS_V_ON 0x08U
uint8_t settings_avg(const struct settings *s);  // 0 for any other content

// 0 the default (25), else 1 + the index of the number. Whether they are on isn't kept: a scope that starts waiting for
// triggers looks dead
unsigned settings_segs(const struct settings *s);  // the index; any other content gives the default's

// Channel CH's vdiv_code(); 0 (off) for one this build doesn't know
unsigned settings_vdiv(const struct settings *s, int ch);
void settings_set_vdiv(struct settings *s, int ch, unsigned code);
// A V12 record from before the merge of 2026-12-23: its Show as moved to dec_ascii and spare_e
void settings_from_v12(struct settings *s, const void *raw, uint16_t len);

// The references' state (refs_app.h's: bits 0-3 shown, 4-7 follow the scale, 8 source CH2) with a check byte, as old
// records hold any content there: bytes that fail the check (all zero included) read as 0, none shown and CH1
uint16_t settings_refs(const struct settings *s);
void settings_set_refs(struct settings *s, uint16_t v);

// More switches (SETTINGS_M_*) in spare_tc[2], with a check byte in spare_tc[3] (2026-12-03): old thermocouple bytes,
// zeros or a failed check read as 0, all off. Older builds keep any content there and write zeros.
#define SETTINGS_M_SINGLE_SAVE 0x01U  // Trigger > Save on Single
#define SETTINGS_M_CONTRAST 0x02U     // System > Colours: High contrast
#define SETTINGS_M_DEC_TABLE 0x04U    // Decode > View: Table
#define SETTINGS_M_LOGINT_SHIFT 3U    // Meter > Log interval: mlog.h's index, 0 (1 s) the default
#define SETTINGS_M_LOGINT 0x78U
#define SETTINGS_M_GEN_LOAD 0x80U   // Generator > Load 50 ohm (2026-12-04; else High-Z)
#define SETTINGS_M_ALL 0xFFU
uint8_t settings_more(const struct settings *s);
void settings_set_more(struct settings *s, uint8_t v);

// The generator's library shape in spare_tc[0] (bits 0-6: enum genwave; bit 7: Arb is the shape), a check byte in
// spare_tc[1] (2026-12-04). gen_shape holds sine then, so an older build, which refuses a core with a shape past
// pulse, keeps the record and plays a sine. Zeros, a failed check or an unknown shape read as 0: StairUp, not chosen.
#define SETTINGS_ARB_ON 0x80U
#define SETTINGS_ARB_WAVE 0x7FU
uint8_t settings_arb(const struct settings *s);
void settings_set_arb(struct settings *s, uint8_t v);

// The decode protocol (enum decode_proto). One past SPI goes in dec_ext with a check byte, and the core's dec_proto
// holds UART, so an older build, which refuses a core protocol past SPI, keeps the record and decodes UART.
// Bit 7 of dec_ext: RS-485, CAN or Modbus from one channel (dec_source), else CH1 - CH2. dec_baud is CAN's bit rate for CAN.
#define SETTINGS_DEC_RX 0x80U
uint8_t settings_dec_proto(const struct settings *s);
bool settings_dec_rx(const struct settings *s);
void settings_set_dec_proto(struct settings *s, uint8_t p, bool rx);

// The record is a run of blocks, each appended by a later build and never changed (AGENTS.md): a record of any
// length gives the blocks it holds whole and the defaults for the rest, and a block that fails its check gives its
// defaults alone. A new field is a new block here, with its own check.
extern const struct slog_block settings_blocks[];
extern const int settings_block_count;

#endif
