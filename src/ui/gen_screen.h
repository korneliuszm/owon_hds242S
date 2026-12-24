// Generator screen, drawn from a view the application fills (src/gen_ui.c): status bar, a preview of the
// waveform from its settings, the settings rows (one edited in place) and one-line soft keys. Hardware-free.
#ifndef UI_GEN_SCREEN_H
#define UI_GEN_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

#include "../gentime.h"
#include "widgets.h"

enum { UI_GEN_SINE, UI_GEN_SQUARE, UI_GEN_RAMP, UI_GEN_PULSE, UI_GEN_TRI, UI_GEN_ARB, UI_GEN_TIMED,
       UI_GEN_SHAPES };  // gen.h's enum gen_shape
enum { UI_GEN_ROW_SHAPE, UI_GEN_ROW_FREQ, UI_GEN_ROW_AMP, UI_GEN_ROW_OFFSET, UI_GEN_ROW_DUTY, UI_GEN_ROW_SYM,
       UI_GEN_ROW_OUTPUT, UI_GEN_ROW_LOAD, UI_GEN_ROW_WAVE, UI_GEN_ROW_RATE, UI_GEN_ROW_HIGH, UI_GEN_ROW_LOW };
#define UI_GEN_ROWS_MAX 7

// Plain data, compared by its bytes (gfx_view_hash; clear it before filling)
typedef struct {
    bool on, usb;
    bool ble;  // a BLE host sent a command lately (blue)
    int battery;            // percent, < 0 unknown
    bool battery_low;       // below the warning threshold: the icon in red
    bool battery_charging;  // PB0 low: a bolt on the icon
    uint8_t shape;          // UI_GEN_*
    int32_t freq_hz, amp_mv, offset_mv;
    uint16_t freq_mhz;  // below 1 kHz: the millihertz after freq_hz (0.4 Hz: 0 and 400); 0 from 1 kHz up
    uint8_t duty, symmetry;  // percent: pulse high time, ramp rise time
    struct gentime high, low;  // the timed pulse's
    uint8_t arb;            // the library shape (genwave.h) Arb plays
    const uint16_t *codes;  // Arb plays the host's table instead: its codes, 0-4095 (NULL: the library shape)
    uint16_t points;        // their count
    uint32_t rate;          // their samples a second; freq_hz is then what the table repeats at
    uint32_t codes_rev;     // moves with every table loaded, so the view's hash sees a new one
    bool levels_fixed;      // amplitude and offset can't change (fallback calibration)
    uint16_t lent_mv;       // Gen Out plays the trigger's pulse, 0 V to this; 0: the generator
    bool load50;            // the figures are at a 50 ohm load (else High-Z)
    uint8_t sel;            // selected row, an index into ui_gen_rows()
    bool editing;
    ui_numedit_t edit;      // the selected number while editing
    char toast[32];         // "" for none
} ui_gen_view_t;

// The rows the view shows, in order (duty only for pulse, symmetry only for ramp, wave only for Arb, the sample rate
// in the frequency's place for the host's table, the high and low times there for the timed pulse); returns their count
int ui_gen_rows(const ui_gen_view_t *v, uint8_t rows[UI_GEN_ROWS_MAX]);
void ui_gen_draw(const ui_gen_view_t *v);
// Waveform value at phase P (0 <= p < 1), -1 ... +1, as the preview draws it (ARB: library shape ARB)
float ui_gen_wave(uint8_t shape, float p, uint8_t duty, uint8_t symmetry, uint8_t arb);
extern const char *const ui_gen_time_units[GENTIME_UNITS];
// "1ms", "0.25s", "12.345ms"; what the timed pulse repeats at alike. OUT holds 16 bytes
char *ui_gen_time(char *out, struct gentime t);
struct gentime ui_gen_period(struct gentime high, struct gentime low);  // to the thousandth of its unit
const char *ui_gen_shape_label(const ui_gen_view_t *v);  // the shape, or for Arb the library shape's name or "User"

#endif
