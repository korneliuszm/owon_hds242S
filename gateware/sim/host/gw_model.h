// Our gateware's core as a C++ model built by Verilator (fh_host.v: fh_core and the panel's timing), for host tests:
// its bus run pin by pin with the firmware's EXMC timing, time in clocks of 8 ns (docs/gateware-firmware.md step 2).
// One model per process. A test's fpga_read and fpga_write call gw_read and gw_write; its board_millis gw_millis.
// The library comes twice (tests/gw_model.cmake). gw_model: the design as built. gw_model_quick, for tests that wait for
// frames and milliseconds rather than measure them: the panel's frame, the attenuators' rest, the counters' gate, Auto's
// wait and gw_millis all run 3.46 times faster against the captures, so the firmware sees each in its usual time.
#ifndef GW_MODEL_H
#define GW_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct gw_config {
    uint32_t reset_clocks;  // reset held this long from the start; 0: fh_top's, 2 + 65,536 (0.52 ms)
    uint32_t seed;          // registers without a reset start random from it (0: 7, as run.py's Verilator runs)
};

// The ADC's bytes as the pads' DDR registers took them in one clock, on our rising and falling edge
struct gw_adc {
    uint8_t a_rise, a_fall, b_rise, b_fall;
};
typedef void (*gw_adc_fn)(void *user, uint64_t clock, struct gw_adc *s);

// The pins the core drives, as they stand after the last clock
struct gw_pins {
    bool adc_clk_on, adc_clk_late;
    uint8_t adc_route;  // bit 0 J4 (CH2 to both halves), bit 1 G3 (CH1)
    uint8_t adc_steps;  // the PLL's phase steps taken, modulo 64
    uint8_t fe_att, fe_gain, fe_dc, fe_bwl, fe_pos;
    uint16_t dac;
    bool gen_off, gen_range, gen_offset;
    bool backlight, buzzer, probe_comp, lcd_reset;
    uint8_t meter;  // bit 0 T13 (stock's 54 kHz while METER bit 0 is 1), bit 1 T14 (METER bit 1)
    uint32_t reboots;  // reload requests (REBOOT_KEY) since gw_open
    uint8_t reboot_addr;
};

bool gw_open(const struct gw_config *cfg);  // NULL: defaults; false if one is already open
void gw_close(void);

// One bus access each, with fpga.c's timing: a write 140.7 ns, a read 158.4 ns (about 18 and 20 clocks)
void gw_write(uint8_t index, uint16_t value);
uint16_t gw_read(uint8_t index);
uint32_t gw_bus_errors(void);  // reads whose answer moved after the MCU's latest sampling moment

// The PLL's lock lost for n clocks (they run on), then fh_top's reset: 65,536 clocks more. RESET_KEY resets alike
void gw_drop_lock(uint64_t n);

void gw_run_clocks(uint64_t n);
void gw_run_us(uint32_t us);
uint64_t gw_clocks(void);  // clocks since gw_open
uint64_t gw_time_ns(void);
uint32_t gw_ms_ns(void);   // the model's time a millisecond of the MCU takes: 1,000,000, in the quick model 289,000
uint32_t gw_millis(void);  // those since gw_open, for board_millis

void gw_adc_source(gw_adc_fn fn, void *user);  // called before every clock's edge; NULL: every byte 0
void gw_get_pins(struct gw_pins *p);

// The panel's picture, rebuilt from its pins as sim/models/panel_model.v does: 320 x 240 RGB565 from the top left
uint32_t gw_panel_frames(void);       // complete frames seen since gw_open
const uint16_t *gw_panel_frame(void);  // the last complete one; NULL before the first

#ifdef __cplusplus
}
#endif

#endif
