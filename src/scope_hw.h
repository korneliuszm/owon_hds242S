// The scope's backend: the register-level half of scope.c, one per gateware, chosen once at boot by the FPGA's
// ID registers (docs/gateware-firmware.md). Each call says what changed in scope.c's state (scope_priv.h).
#ifndef SCOPE_HW_H
#define SCOPE_HW_H

#include <stdbool.h>
#include <stdint.h>

#include "deepread.h"
#include "scope.h"

struct scope_hw_status {
    uint16_t r3e, r3c;     // stock's stopped and triggered words, for scope_info and the status block
    int16_t max, min;      // CH1's maximum and minimum, counts
    bool stopped, triggered;
};

// Segments: n (2-239) taken at the next capture, 0 off. The others are of the record's, also once they are switched off;
// segment 1 is the oldest held. show() is for a stopped scope
struct scope_hw_seg {
    bool (*can)(void);
    void (*set)(unsigned n);
    void (*state)(struct scope_segs *s);
    bool (*show)(unsigned i, bool all);
    bool (*time)(unsigned i, int64_t *t64);  // its trigger since the run's start, 1/64 ns
};

// Trigger out's two registers (trigout.c) and the generator's cycle as the trigger's source
struct scope_hw_trgout {
    bool (*can)(void);
    void (*write)(uint16_t mode, uint16_t width);  // TRIG_OUT, TRIG_OUT_WIDTH
};

struct scope_hw {
    uint32_t (*depth)(void);        // record values a channel: the stored record's stopped, else the capture's
    uint32_t (*whole_depth)(bool running);  // the most the next capture holds (running: takes); NULL: depth_max
    // Ours picks its own rate, so these three follow its records; NULL: timebase.c's, stock's
    void (*hlimits)(bool pan, int32_t h_cap, int32_t *lo, int32_t *hi);  // scope_set_hoff's; pan: of the stored record
    double (*rate_hz)(unsigned tb);  // scope_timebase_rate_hz
    uint32_t (*trig_step_ns)(void);  // scope_trig_step_ns
    // Whether the stored record can be drawn at timebase tb; view() then draws a stopped one at sc.tb, at the channels'
    // positions. NULL: a stopped record keeps the timebase and positions it was taken with (stock's)
    bool (*zooms)(unsigned tb);
    uint32_t depth_max;             // the most any capture holds (WAV: windows, ACQ:MDEP)
    bool fine;                      // takes timebases between the list's steps (timebase.h), and V/div (vdiv.h)
    // What may run on it: Auto Setup needs measure()'s readings, self calibration a known ADC clock phase
    bool autoset;
    bool (*selfcal)(void);
    bool own_trims;                 // self calibration's trims are its own, stored apart from stock's
    bool trig_kinds;                // the trigger kinds, their limits, level 2, holdoff, noise reject (trigger())
    void (*init)(void);             // the boot setup after fpga_wait_ready; calls scope_priv_setup for its full setups
    void (*poll)(struct scope_hw_status *s);  // every main-loop pass: status, and what the gateware needs each pass
    void (*relay_poll)(void);       // ends an attenuator relay pulse when its time is up
    void (*relay_release)(void);    // ends it now
    bool (*relay_pulsing)(void);    // the coils are driven
    void (*channel)(int ch);        // a channel's whole front end and its trigger levels (range, gain, position)
    void (*rescale)(void);          // running, a V/div changed within its range: the display gain alone (with `fine`)
    void (*position)(int ch);       // a channel's position, then its trigger levels
    void (*ch2)(bool on);           // CH2 switched on or off: the front end for the new channel set
    void (*input)(void);            // the couplings
    void (*bwl)(void);              // the bandwidth limits
    void (*trims)(bool d0, bool zero1, bool zero2);  // the interleave trims; d0, zero1, zero2: what moved
    void (*levels)(int ch);         // a channel's trigger levels
    void (*trigger)(void);          // source, edge, sweep and coupling
    void (*force)(void);            // a trigger now
    void (*run)(bool run);          // starts or stops the acquisition, the setup unchanged; never waits
    // A Stop: true if the capture under way wrote over the shown record and is let finish (poll then reports
    // stopped), false to stop now with run(false). NULL: never (stock's, whose record survives a stop)
    bool (*stop_soon)(void);
    uint32_t (*busy_ms)(void);      // scope_busy_ms; NULL: 0
    bool (*has_record)(void);       // scope_has_record; NULL: always one
    void (*peak)(bool on);          // peak detect or sample, taken at the next capture
    void (*hires)(bool on);         // high resolution, taken at the next capture; NULL: none (stock)
    // Averaging of 2^log2n captures, taken at the next capture; can_average NULL or false: none (stock's)
    bool (*can_average)(void);
    void (*average)(bool on, unsigned log2n);
    // As a pause begins: true if the running acquisition's record is read as it is, so nothing stops. NULL: never.
    // With segments it picks the newest one, which then is the record until the pause ends
    bool (*reads_on)(void);
    const struct scope_hw_trgout *trgout;  // NULL: none (stock's)
    bool (*can_serial)(void);       // the UART trigger (SCOPE_TK_SERIAL); NULL: never (stock's)
    bool (*can_i2c)(void);          // the I2C trigger; NULL: never (stock's)
    const struct scope_hw_seg *seg;  // the record memory in segments; NULL: never (stock's)
    bool (*can_persist)(void);      // scope_can_persist, and its setting; NULL: never (stock's)
    void (*persist)(bool on);
    bool (*can_sinc)(void);         // scope_can_sinc, and its setting; NULL: never (stock's)
    void (*sinc)(bool on);
    bool (*can_thin)(void);         // scope_can_thin, and its setting; NULL: never (stock's)
    void (*thin)(bool on);
    void (*clear)(void);            // scope_clear_display; NULL: nothing adds up on the screen (stock's)
    // the record length asked, taken at the next capture, depth_max: the whole memory; NULL: stock's only
    void (*set_depth)(uint32_t values);
    void (*capture)(void);          // a full acquisition setup at sc.tb, sc.h_win and sc.layers, started
    void (*layers)(void);           // the display layers as sc.layers says (03; ours has the same register)
    void (*view)(void);             // stopped or paused: the screen's window over the stored record
    void (*window)(struct scope_window *w);
    void (*display)(struct scope_display *d);  // scope_display: the marks as the trace is drawn
    // The stored record's timebase and channel set, which a Stop before a new setup's first record keeps from the
    // old setup; NULL: the applied ones (stock's, whose record follows the setup)
    void (*shown)(unsigned *tb, bool *one);
    int (*gen_group)(bool open);  // scope_gen_group: NULL with no generator group
    void (*settled)(void);          // scope_settled: the stored settings are in
    // scope_fpga, and scope_down's half: nothing written or read until init. Both NULL: not watched (stock's)
    enum scope_fpga_state (*fpga)(void);
    void (*down)(void);
    uint32_t (*fresh_ms)(void);     // scope_fresh_ms
    void (*measure)(int ch, struct scope_meas *m);
    int (*screen)(int ch, int8_t *dst, unsigned n);  // scope_read_screen
    // The gateware's own reference slots, drawn below the frame (scope_ref_*): how many; NULL, none (stock's)
    unsigned (*ref_slots)(void);
    void (*ref_column)(unsigned slot, int x, int top, int bottom);
    void (*ref_show)(unsigned mask);
    // n values from value first of the record of length len (stock: first 0 only); false if the gateware didn't
    // answer (logged, d's waits filled)
    bool (*record)(int ch, int8_t *dst, uint32_t first, unsigned n, uint32_t len, struct deep_info *d);
    void (*wait_stop)(void);        // after a pause: until the acquisition has stopped (bounded, logged)
    const volatile uint32_t *(*trace)(uint32_t *count);  // scope_trace
};

extern const struct scope_hw scope_hw_stock;  // scope_hw_stock.c: Owon's gateware
extern const struct scope_hw scope_hw_fh;     // scope_hw_fh.c: FreeHDS's own (gateware/)
extern const struct scope_hw *scope_hw;       // the one in use; stock's until scope_hw_choose

// Our gateware is up when ID0, ID1 and READY read 4648, 4453, 0001, in that order (docs/gateware-registers.md): a
// floating bus that keeps its last value can't give three different ones. Anything else is taken for stock's.
#define SCOPE_HW_ID0 0x00U
#define SCOPE_HW_ID1 0x04U
#define SCOPE_HW_ID0_IS 0x4648U  // of every image of ours
#define SCOPE_HW_ID1_IS 0x4453U
#define SCOPE_HW_FEATURES 0x0FU      // our gateware's: what an image has beyond VERSION 1's first, 0 in those
#define SCOPE_HW_F_GEN_ZERO 1U       // 57, held while the generator's group is shut
#define SCOPE_HW_F_RESET 2U          // 0E, our reset by command
#define SCOPE_HW_F_REPEAT 4U         // captures that follow by themselves, a frame's drawn as one picture
#define SCOPE_HW_F_EXTREMES 8U       // the maximum and minimum over every capture of a picture
#define SCOPE_HW_F_PERSIST 16U       // DC, the highest and lowest level each column has reached
#define SCOPE_HW_F_TWO_LEVELS 64U    // a frame's last capture bright, the others dim: nothing to write
#define SCOPE_HW_F_AVERAGE 128U      // averaging: 28, 29, the mode's bit 9
#define SCOPE_HW_F_SEGMENTS 32U      // the record memory in segments, a trigger each
#define SCOPE_HW_F_TRGOUT 256U       // trigger out (3C, 3D) and the generator as the trigger's source
#define SCOPE_HW_F_INTERP 512U       // DD, the sin(x)/x curve
#define SCOPE_HW_F_SERIAL 1024U      // 3F, trigger kind 7: UART
#define SCOPE_HW_F_THIN 2048U        // DD bit 1, a pen of one pixel
#define SCOPE_HW_F_I2C 8192U         // 3F bit 15: I2C (bit 12 says HDS2202S's image)
#define SCOPE_HW_F_CIC2 16384U       // 18 bits 9:8, high resolution's second filter
#define SCOPE_HW_FEATURES_USED 28671U  // this build's: the log names an image that lacks one
bool scope_hw_ours(uint16_t id0, uint16_t id1, uint16_t ready);
bool scope_hw_read_ours(void);  // reads the three in that order; gateware.c's check too
void scope_hw_choose(void);     // once, at scope_init

#endif
