// UI widgets over gfx: status bar, soft keys, readouts, meter digits, numeric editor, message box, toast.
// Immediate mode: each call draws from the state it is given; the caller redraws what changed.
#ifndef UI_WIDGETS_H
#define UI_WIDGETS_H

#include <stdbool.h>
#include <stdint.h>

#include "fonts.h"
#include "gfx.h"

// Screen layout. The FPGA's graticule is fixed at x 10-311, y 19-220 (stock's), so bars sit above and below it.
#define UI_STATUS_H 19                  // rows 0-18
#define UI_GRID_X 10
#define UI_GRID_Y 19
#define UI_GRID_W 302
#define UI_GRID_H 202
#define UI_FOOT_Y 221                   // rows 221-239 under the grid (the scope's readouts before 2026-12-05)
#define UI_FOOT_H 19
#define UI_KEYS_H 32                    // OpenOSC's cards, on every screen: over the grid's lowest 13 rows
#define UI_KEYS_Y (GFX_H - UI_KEYS_H)
#define UI_KEY_GAP 4
#define UI_KEY_W ((GFX_W - 4 - 3 * UI_KEY_GAP) / 4)  // 76, as OpenOSC's cards

typedef struct {
    const char *title;  // NULL or "": an empty card, or with a value the value alone (one-line keys)
    const char *value;  // second line on cards, after the title on one-line keys; may be NULL
    uint8_t colour;     // the value's colour (0: UI_TEXT), and the selected card's fill (0: UI_ACCENT)
    bool live;          // the key does something now; inert keys are drawn as an empty frame, muted
} ui_key_t;

// Four keys for F1-F4 at row Y, H high: cards (title over value) when H >= 26, else one line each. As OpenOSC's: a
// live card filled, the selected one in its colour with black text, an inert one a frame
void ui_softkeys(const ui_key_t keys[4], int y, int h, int selected);
const gfx_font_t *ui_card_value_font(const char *v);  // font_medium, or font_small for a value too wide for it
int ui_softkey_value_w(const char *title);  // a one-line key's room for its value (font_medium) after TITLE (or none)

typedef struct {
    bool running;
    const char *state;       // the pill's word: "AUTO", "TRIG", "WAIT", "STOP"; NULL: RUN or STOP
    int battery;             // percent; < 0 unknown
    bool battery_low;        // red icon
    bool battery_charging;   // a bolt over the icon
    bool usb, gen;
    bool ble;                // a BLE host sent a command lately
} ui_status_t;

// The top bars' marks, one-letter pills (owner, 2026-12-05: the words crowded the scope's): USB host light, a BLE
// host lately blue, the generator's output on green. ui_link_marks draws the first two right to left from R and
// returns the left edge, less a gap
#define UI_USB_MARK "U"
#define UI_BLE_MARK "B"
#define UI_GEN_MARK "G"
int ui_link_marks(int r, bool usb, bool ble);
int ui_status_bar(const ui_status_t *s);  // returns the left edge of the icons at its right (BLE, USB, GEN, battery)
// 17x9 icon; red when LOW (powermgr.h's threshold); a white bolt over it while CHARGING (not drawn when unknown)
void ui_battery(int x, int y, int percent, bool low, bool charging);
// "NN%" ending 3 px left of the icon at X (none when unknown); returns the right edge for the next mark, less a gap
int ui_battery_text(int x, int percent, uint8_t colour);

// Rounded tag with text; returns the x after it
int ui_tag(int x, int y, int h, const char *text, const gfx_font_t *f, uint8_t bg, uint8_t fg);
// The high-voltage mark: a yellow warning triangle with a black lightning bolt, H tall, X, Y its top left; the x after it
int ui_hv_mark(int x, int y, int h);
uint8_t ui_channel_colour(int ch);

// The top bars' text row from Y: its capitals centred on the pills (rows 1-17)
int ui_readout_y(int y);
// A trigger edge, 9 x 11 from x, y: a step with an arrowhead pointing up (0, rising) or down (1), or both between the two
// levels (2, either; scope.h's enum scope_edge); returns its right end
int ui_edge_icon(int x, int y, unsigned edge, uint8_t c);

// A strip item (scope_screen.c): a label and its value
typedef struct {
    const char *name;
    const char *value;
    uint8_t colour;  // 0 for UI_TEXT
} ui_meas_t;

// Panel of measurement rows (12 px each) with an optional title; returns its height
void ui_panel(int x, int y, int w, int h);  // surface with a frame

// The meter's seven-segment digits right-aligned in the box x, y, w, h and centred in its height, at one height for
// every reading (the widest's that fits), 0.8 wide or 0.7 when needed, a leading 1 a half digit; returns their height
int ui_meter_digits(int x, int y, int w, int h, const char *value, uint8_t colour);

// Trend of the N newest columns of a ring (CAP slots, oldest at FIRST) in a graph of SLOTS columns, newest at the
// right. A column is its lowest and highest value (a bar when they differ; NaN a gap, +inf OL in both); autoscaled to
// at least MIN_SPAN, scale labels in UNIT at the right
typedef struct {
    const float *lo, *hi;
    int cap, first, n, slots;
    float min_span;
    const char *unit;
    const char *span;  // the graph's time span, e.g. "60 s"; NULL for none
    uint8_t colour;
} ui_trend_t;

// MOST rows crossed (two colour runs each: docs/internals.md "Run limit"): a noisier trend gets bars of 2-32 readings
void ui_trend(int x, int y, int w, int h, const ui_trend_t *t, int most);

// Message box centred on the screen; TEXT may hold '\n'
void ui_msgbox(const char *title, const char *text, uint8_t accent);  // a line with tabs: a table's row
// The firmware's one progress bar (power-off box, Auto Setup): a 12 px frame with the fill inside, PERMILLE 0-1000
void ui_progress_bar(int x, int y, int w, int permille);
// Box centred on the screen with a title, the bar, and a hint line under it (as the power-off box); the loader's
// update box is this one too, with the byte count as the hint
#define UI_PROGRESS_W 200
#define UI_PROGRESS_H 64
void ui_progress_box(const char *title, int permille, const char *hint);
// Toast: one line in a pill, centred above the footer
void ui_toast_at(const char *text, uint8_t colour, int y);  // the same, 18 px high from row Y

// Fixed-point number editor: Left/Right pick the digit (first: one below the value's leading digit), Up/Down
// change it (or step the grid, below), F1 confirms, F4/Back cancels
#define UI_NUM_HEX 16U  // decimals of a whole number edited in hex digits, with 0x before them
typedef struct {
    int32_t value, min, max;  // in units of 10^-decimals
    int32_t start;            // value when editing began, restored on cancel
    uint8_t decimals;
    uint8_t digits;           // digits shown, integer and fraction together
    uint8_t cursor;           // digit being changed, 0 = least significant
    bool grid;                // Up/Down step on the 1, 2 ... 9 x 10^n grid until Left/Right pick a digit
    int32_t quantum;          // > 0: the smallest change that applies; a step is at least this (ui_numedit_quantum)
    const char *unit;
} ui_numedit_t;

enum { UI_EDIT_NONE, UI_EDIT_CHANGED, UI_EDIT_DONE, UI_EDIT_CANCEL };

void ui_numedit_begin(ui_numedit_t *e, int32_t value, int32_t min, int32_t max, uint8_t decimals,
                      uint8_t digits, const char *unit);
// A frequency-like number: Up/Down walk the 1, 2 ... 9 x 10^n grid (a step back returns to the same value, an off-grid
// value goes to its neighbour in the direction pressed), Left/Right switch to the digits (OpenOSC #38's steps)
void ui_numedit_grid(ui_numedit_t *e);
// Steps of at least Q (a trigger level's count): the cursor stays at or above the digit just under Q
void ui_numedit_quantum(ui_numedit_t *e, int32_t q);
// The next grid value above (DIR > 0) or below V, kept within MIN..MAX
int32_t ui_grid_step(int32_t v, int dir, int32_t min, int32_t max);
int ui_numedit_key(ui_numedit_t *e, int key);
// Draws the digits right-aligned in x..x+w, the cursor digit highlighted; returns the left edge used
int ui_numedit_draw(const ui_numedit_t *e, int x, int y, int w, int h, const gfx_font_t *f);
void ui_numedit_keys(const ui_numedit_t *e, ui_key_t keys[4]);

// "-12.34" from -1234 with 2 decimals; OUT holds at least 14 bytes. Returns OUT.
char *ui_fmt_fixed(char *out, int32_t v, uint8_t decimals);
// 4 significant digits with an SI prefix (p n µ m k M G) and UNIT: 0.48 "V" -> "480.0mV"; no printf.
// OUT holds at least 12 bytes plus the unit. Returns OUT.
char *ui_fmt_si(char *out, float v, const char *unit);
char *ui_fmt_si3(char *out, float v, const char *unit);  // three digits: the cursors', whose steps are 1/300 of the screen
char *ui_fmt_si_short(char *out, float v, const char *unit);  // trailing zeros dropped: "500kS/s", "12.5MHz"

#endif
