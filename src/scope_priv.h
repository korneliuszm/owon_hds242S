// scope.c's state and front-end values as the backends (scope_hw.h) read them: for scope.c and scope_hw_*.c only.
// scope.c alone changes the settings and run state; a backend turns them into register writes and counts in sc.info.
#ifndef SCOPE_PRIV_H
#define SCOPE_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include "scope.h"

#define COUNTS_PER_DIV 25
#define RANGE_COUNT 10

struct chan {
    uint8_t range;
    int16_t pos;      // counts, 25 per division
    int32_t trig_uv;  // trigger level at the BNC in microvolts, as stock keeps it (2.80 mV at 10 mV/div)
    bool on;
    uint16_t probe;   // 1, 10, 100, 1000: scales only what is shown and replied
    int32_t trig_ac_uv;  // level for AC trigger coupling (and LF reject), at the BNC: relative to the signal, not the position
    uint8_t input;       // enum scope_input: 0 (DC) by default
    bool bwl;
    uint8_t rec_range;   // the range the stored record was taken at (set at a stop)
    int32_t trig2_uv, trig2_ac_uv;  // the second level (our gateware's runt, window, slope), as trig_uv, trig_ac_uv
    int16_t rec_pos;     // and its position: the samples hold it
    uint32_t uv;         // V/div as set, microvolts (vdiv.h): the range's, or a fine one the display magnifies to
    uint32_t rec_uv;     // the one at the stop
};

struct scope_core {
    struct chan ch1, ch2;
    struct {
        uint8_t source;
        uint8_t edge;  // enum scope_edge
        uint8_t coupling;  // enum scope_trig_coupling (settings +0x41 in stock)
        enum scope_sweep sweep;
        enum scope_sweep sweep_hw;  // the one the gateware has: one chosen while stopped is written at Run
        uint8_t kind, when;        // enum scope_trig_kind, scope_when: Edge, Greater under stock's gateware
        uint16_t nth;
        uint32_t low_ns, up_ns, hold_ns;  // the limits (Timeout's and the Nth edge's time: low_ns), holdoff
        bool nrej;                 // noise reject (our gateware only)
        bool gen;                  // the generator's cycle is the source, not the channel (our gateware only)
        struct scope_serial ser;   // the UART trigger's settings and its line's format
        struct scope_serial_line line;
        struct scope_i2c i2c;
        uint8_t sda;               // I2C: its channel, SCL the other
    } trig;
    struct {
        bool ok, tdelay_ok;  // record parts plausible
        int16_t trim_half, il_a, il_b;
        uint8_t d0;
    } cal;
    unsigned tb, tb_applied;  // the timebase set; the one the acquisition runs
    bool running, paused;     // paused: stopped for a host's record reads, the run state kept (scope_pause)
    bool paused_on;           // paused without stopping the backend, whose record is read as it runs (reads_on)
    uint16_t layers;          // display layers as last written (03): 1 the MCU's frame, 3 with the traces
    int32_t h_win;            // the horizontal position of the window on screen
    struct {  // the capture's setup, at Stop
        bool valid, one;
        unsigned tb;
        int32_t h;
    } cap;
    struct {  // stopped pan: the window over the stored record
        bool on;
        int32_t start;
        uint16_t first, last;
    } pan;
    struct scope_info info;
};
extern struct scope_core sc;

static inline bool scope_two(void) { return sc.ch1.on && sc.ch2.on; }
static inline struct chan *scope_chan(int ch) { return ch == 2 ? &sc.ch2 : &sc.ch1; }
static inline uint16_t scope_chan_mask(void) { return (uint16_t)((sc.ch1.on ? 1U : 0U) | (sc.ch2.on ? 2U : 0U)); }
// UART and I2C compare the line itself (the gateware refuses the mean); the coupling set waits for another kind
static inline bool scope_trig_ac(void) { return sc.trig.coupling && !scope_kind_bus(sc.trig.kind); }
// Stock keeps a level per channel and coupling (settings +0x44); in AC its counts exclude the position
// (080212C0, 08021454; emulated: an AC level stayed put when the position moved)
static inline int32_t *scope_level_of(struct chan *c) { return scope_trig_ac() ? &c->trig_ac_uv : &c->trig_uv; }
static inline int scope_level_pos(const struct chan *c) { return scope_trig_ac() ? 0 : c->pos; }
static inline int32_t *scope_level2_of(struct chan *c) { return scope_trig_ac() ? &c->trig2_ac_uv : &c->trig2_uv; }
uint32_t scope_priv_bit_time(void);  // the UART trigger's, in 1/256 clock of 8 ns; 0: no baud rate, or one too fast

uint8_t scope_priv_rec_range(const struct chan *c);  // rec_range while stopped, range while running
int scope_priv_rec_pos(const struct chan *c);        // the same of the position
uint16_t scope_priv_range_mv(int r);
bool scope_priv_rolls(unsigned t);  // the timebase rolls in the Timebase > Mode set
void scope_priv_setup(uint16_t lay);  // a full setup at the timebase set, layers lay (bookkeeping, then the backend)

// The front end's values from the calibration record and the trims, in stock's register units, which our gateware
// takes as they are (docs/gateware-registers.md: VRT_TRIM, FE_LINES, FE_POS, VRT_OFFSET, VRT_CLIP)
uint16_t scope_fe_trim(uint8_t range);  // CH1's ADC half A at a range (59)
uint16_t scope_fe_trim_b(void);         // half B: CH2's own with two channels, else CH1's plus the trims (5A)
uint16_t scope_fe_pos_dac(int ch);      // a channel's position DAC (50, 51)
uint16_t scope_fe_d0(void);             // the ADC clock phase (D0)
uint16_t scope_fe_input(void);          // couplings, 2 bits a channel (29)
uint16_t scope_fe_gain(bool with_ch2);  // gain codes, CH2's in bits 5:3 (58)
uint16_t scope_fe_att(void);            // attenuators: bit 0 CH1, bit 1 CH2 (2A)
void scope_fe_interleave(int32_t *off, int32_t *clip);  // half B's offset and the clip limit (B3, B4-B7)

// A bench hold on the front end's registers (fpga_bench.c, our gateware only): told before the backend writes a
// channel's position, after a full setup (which may rewrite the ADC clock) and every poll. NULL while nothing is held.
#define SCOPE_FE_POS1 1U
#define SCOPE_FE_POS2 2U
#define SCOPE_FE_SETUP 4U
#define SCOPE_FE_POLL 8U

// Our gateware's ADC timing, from stage 4's sweep (docs/gateware-registers.md "ADC timing"). Half B's data comes half a
// period after A's: taken on the falling edge. Interleaved (ADC_CLOCK bit 1) its clock runs late itself: rising
#define FH_ADC_PHASE 3U
#define FH_ADC_EDGES(clock) ((clock) & 2U ? 0U : 8U)
extern void (*scope_fe_bench)(unsigned what);

#endif
