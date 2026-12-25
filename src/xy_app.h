// The scope's X-Y view (CH1 across, CH2 up) and component tester, over the grid as the FFT view is. HDS242S V12 only.
//
// The tester drives the part from Gen Out through a series resistor: CH1 on Gen Out, CH2 on the part, the part's other
// end and both grounds on one ground. It borrows the generator, both channels, the timebase and the sweep, and gives
// every one back on any way out (xy_app_cancel); nothing is saved meanwhile (xy_app_borrowing).
#ifndef XY_APP_H
#define XY_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "xy.h"

enum xy_field { XY_F_MODE, XY_F_FREQ, XY_F_RES, XY_FIELDS };
// MODE enum xy_mode; FREQ 0-2: 50, 500, 5000 Hz; RES 0-4: the series resistor fitted, 100, 1k, 2k, 10k, 100k ohm
enum xy_mode { XY_OFF, XY_PLOT, XY_TESTER, XY_MODES };
#define XY_FREQS 3
#define XY_RESISTORS 5

int xy_app_get(enum xy_field f);
// Out of range: ignored. False: the tester is refused (no generator, or the trigger's pulse holds Gen Out)
bool xy_app_set(enum xy_field f, int v);
void xy_app_cancel(void);    // the view off, what the tester borrowed given back; does nothing when off
bool xy_app_borrowing(void); // the tester runs: the settings are its own, not the ones to save

enum xy_state { XY_READING, XY_OK, XY_SLOW, XY_CH_OFF, XY_FAILED };

struct xy_info {
    uint8_t mode, state, freq, res;
    const uint8_t *bits;       // XY_BYTES, the picture (XY_OK only)
    float v_div, i_div;        // the tester's scales, a division of 25 px
    struct xy_result part;
};
void xy_app_info(struct xy_info *i);
uint32_t xy_app_rev(void);   // changes when what xy_app_info reports does

bool xy_app_key(int key);    // the tester's arrows: Left/Right the frequency, Up/Down the resistor. True if used
void xy_app_poll(uint32_t now);

#endif
