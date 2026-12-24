// Image 3's oscilloscope screen, drawn from a view the application fills: status bar, channel and trigger
// markers, measurement and cursor strips, the soft keys as the footer or an open menu, toast, message box. Hardware-free.
#ifndef UI_SCOPE_SCREEN_H
#define UI_SCOPE_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

#include "menu.h"
#include "widgets.h"

#define UI_SCOPE_MEAS 8           // measurement rows at most
#define UI_SCOPE_MEAS_BOTH 4      // items per channel with both channels' strips
#define UI_SCOPE_LABELS 24        // decode labels on the screen at most
#define UI_SCOPE_READOUT_X 45     // the top bar: the trigger's edge, source and level after the state (test_readout_fit)
// The top bar's record map, fixed left of the battery's widest "100%", then the sample rate right-aligned to it and
// the G, U and B pills packed left of the rate; the widest of all clears the trigger (test_readout_fit)
#define UI_SCOPE_MAP_W 24         // the outline; the record is the 22 px inside
int ui_scope_map_x(void);
#define UI_STRIP_H 14            // a row of the measurement and cursor strips: over the grid, above the decode strip and keys
// The FPGA's grid lines are 25 px apart from (UI_GRID_X, UI_GRID_Y): centre row 119, column 160 (read back)
#define UI_SCOPE_CY (UI_GRID_Y + 4 * 25)  // screen row of 0 V at position 0: 1 px per count
#define UI_SCOPE_CX (UI_GRID_X + 6 * 25)  // trigger point with no horizontal offset
#define UI_TRACE_X0 (UI_GRID_X + 2)       // screen x of readout column 0: the FPGA draws column c at 12 + c

typedef struct {
    bool on;
    char vdiv[8];          // "1V", "500mV"
    const char *coupling;  // "DC"
    const char *probe;     // "1X"; NULL to leave out
    int16_t pos;           // counts above the centre, 25 per division
} ui_scope_ch_t;

typedef struct {
    int16_t x0, x1;  // the frame's first and last readout column, 0-299 (at UI_TRACE_X0 + column)
    char text[12];   // "48", "50W", "ID12"; drawn only where it fits the box
    bool error;      // framing, parity or a missing ACK: drawn red
} ui_dec_label_t;

// The first readout column right of the strip's TAG; may be negative with an empty one
int ui_scope_dec_first(const char *tag);

#define UI_DEC_ROWS 14  // table view: frames shown at once
#define UI_DEC_DATA_X 124  // its Data column, from the grid's left; UART's Char column at UI_DEC_CHAR_X (test_dec_table_fit)
#define UI_DEC_CHAR_X 172

typedef struct {
    char num[5];    // "1"-"200"
    char time[10];  // from the trigger in the table's unit, "-123.45"; "" unknown
    char data[14];  // DEC:DATA?'s text, at most 13: "48!", "S50W+P", "255:FF8000?!", "ID1ABCDEF0R!?" (test_decode_scpi)
    char ascii;     // UART: the character, 0 none
    bool error;     // framing, parity or a missing ACK: drawn red
} ui_dec_row_t;

#ifdef BOARD_HDS242S_V12
#define UI_FFT_COLS 300  // spectrum columns; the plot is that wide, 7 divisions (10 dB each) tall
#define UI_FFT_H 175
// The FFT view over the grid (the traces hidden): the spectrum as column heights from the plot's foot, the marker, labels
typedef struct {
    bool on;
    uint8_t state;     // 0 reading, 1 spectrum, 2 timebase too slow, 3 channel off, 4 read failed
    uint8_t ch;        // 1 or 2: the trace's colour
    uint8_t manual;    // the marker is the cursor the arrows move (else the peak)
    uint16_t cur;      // the marker's column
    uint8_t h[UI_FFT_COLS];
    char tag[20];      // "4096 Hann"
    char marker[26];   // "1.002kHz -9.1dBV"
    char top[10];      // the plot's top level, "+20dBV", "500mV"
    char step[10];     // "10dB/div"
    char axis[5][9];   // frequency labels, left to right
} ui_fft_t;

#define UI_XY_W 300  // the X-Y view's picture: the grid's 12 x 8 divisions, 1 bit a pixel, UI_XY_STRIDE bytes a row
#define UI_XY_H 200
#define UI_XY_STRIDE 38
// The X-Y view and the component tester over the grid (the traces hidden): the picture, two lines over its top
typedef struct {
    bool on, tester;
    uint8_t state;        // 0 reading, 1 ok, 2 timebase too slow, 3 a channel is off, 4 read failed
    const uint8_t *bits;  // state 1
    uint32_t seq;         // changes with the picture
    char head[40];        // what is shown, and the tester's frequency and resistor
    char value[32];       // the tester's finding
    char scale[24];       // the tester's volts and amperes a division
} ui_xy_t;
#endif

// Plain data, no pointers into itself, so views compare by their bytes (gfx_view_hash; clear it before filling)
typedef struct {
    bool running;
    const char *state;  // "AUTO", "TRIG", "WAIT", "STOP"
    char timebase[10];
    uint8_t trig_ch;  // 1 or 2
    int16_t trig_y;  // trigger level, counts above the centre (source's level plus its position)
    int16_t trig_x;  // trigger point, pixels right of the grid's centre; past the grid's edge: an arrow there
    bool trig_hidden;  // rolling: no trigger point
    int battery;     // percent, < 0 unknown
    bool battery_low;  // below the warning threshold: the icon in red
    bool battery_charging;  // PB0 low: a bolt on the icon
    bool usb, gen;
    bool ble;  // a BLE host sent a command lately
    char rate[10];     // the acquisition's sample rate, "500kS/s"; "" none
    uint16_t map_len;  // the record map: record samples, 0 no map (rolling)
    int32_t map_start, map_span;  // the screen's window: its first sample (may lie outside) and its length
    int32_t map_trig;  // the trigger's sample, < 0 none
    ui_scope_ch_t ch[2];
    bool cal_fb;        // CAL tag at the grid's top right: calibration fallback
    bool readouts;      // measurement strip shown
    uint8_t meas_ch;
    bool meas_record;  // the panel measures the stopped record (Measure > Span), not the screen
    uint8_t nmeas;
    const char *meas_name[UI_SCOPE_MEAS];
    char meas_value[UI_SCOPE_MEAS][14];
    bool meas_both;    // two strips: meas_value is CH1's, meas_value2 CH2's, nmeas at most UI_SCOPE_MEAS_BOTH
    char meas_value2[UI_SCOPE_MEAS_BOTH][14];
    const char *key_title[4];  // soft keys F1-F4 while no menu is open: OpenOSC's cards
    char key_value[4][16];
    uint8_t key_colour[4];     // the colour of what a card acts on: its value, its fill when selected
    uint8_t trig_edge;         // scope.h's enum scope_edge; the status bar's trigger summary: edge (or kind), source (trig_ch) and level
    char trig_level[10];
    uint8_t trig_kind;         // scope.h's enum scope_trig_kind: its glyph in the top bar (0 Edge, stock's only)
    bool trig_two;             // a second level (runt, window, slope): its marker too, hollow
    int16_t trig_y2;           // that level, as trig_y
    uint8_t key_sel;           // 1-4: F1-F4 owns the arrows (drawn selected); 0 none
    bool cards;                // the two-line cards over the grid's foot (after a key); else values under the grid
    int32_t gen_hz, gen_mvpp, gen_offset_mv;  // not drawn here: an open generator menu shows them
    char decode[24];      // decode strip's tag ("UART 9600", "I2C: no signal"); "" = decode off, no strip
    uint8_t dec_colour;   // the decoded channel's colour
    uint8_t nlabels;
    ui_dec_label_t labels[UI_SCOPE_LABELS];
    bool dec_table;       // the decode table over the grid instead of the strip (the traces hidden)
    char dec_count[16];   // the table's header right: "21-35 of 120", "no frames"
    const char *dec_unit; // time column's unit: "us", "ms" or "s"
    bool dec_from_start;  // times from the record's first sample (roll mode: no trigger), not the trigger
    uint8_t dec_nrows;
    ui_dec_row_t dec_rows[UI_DEC_ROWS];
    bool trig_gen;        // the generator's cycle is the source: no level, its own colour
    char seg[48];         // segments: which one, of how many, and its times; "" none
    char toast[40];
    const char *msg_title, *msg_text;  // message box over everything when MSG_TITLE is set
    char prog_title[24];     // a procedure runs (Auto Setup, Self calibration): the progress box with this title, PROGRESS permille
    const char *prog_hint;
    int16_t progress;
    bool msg_confirm;        // the box asks: F1 Restore and F4 Cancel cards under it
    const ui_key_t *msg_keys;  // four cards under the message box instead (static array)
    bool cursors;            // two time and two voltage cursors with their readout
    uint8_t cur_sel;         // the arrows move line 1 (0), line 2 (1) or both (2) of the pair CUR_AXIS names
    uint8_t cur_axis;        // 0 the time lines, 1 the voltage lines
    uint8_t cur_ch;          // channel the voltage cursors read: 1 or 2
    int16_t cur_x[2];        // time cursors, 0-UI_CURSOR_COLS: grid line to grid line, 150 the centre
    int16_t cur_y[2];        // voltage cursors, counts above the centre, -100..100
    float cur_s_per_col;     // seconds per column: timebase / 25
    float cur_v_per_count;   // volts per row of CUR_CH at the probe tip
    uint8_t refs;            // bit n: reference Rn+1 drawn (its points from the reader set by ui_scope_ref_reader)
    float ref_gain[4];       // a reference's counts c are drawn at ref_to + (c - ref_from) * ref_gain (Follow scale)
    int16_t ref_from[4], ref_to[4];
    uint32_t ref_sig;        // changes when a reference's points do: the view then differs
#ifdef BOARD_HDS242S_V12
    ui_fft_t fft;
    ui_xy_t xy;
#endif
    uint8_t ref_below;       // bit n: Rn+1's line is drawn below the frame (our gateware's slots): only its tag here,
    int16_t ref_tag_y[4];    // at this row (the middle of its last column; UI_REF_NO_TAG none)
} ui_scope_view_t;

#define UI_CURSOR_COLS 300  // time cursors' last column (x = UI_GRID_X + column), 25 per division
#define UI_CURSOR_MAX 100   // voltage cursors: +-4 div

#define UI_SCOPE_REFS 4
#define UI_REF_POINTS 600  // a reference: 300 columns of (max, min) counts above the centre, as the FPGA's readout
// Where the drawing reads a reference's points (refs.h refs_read): N 0-3, points OFF..; false stops that one
void ui_scope_ref_reader(bool (*read)(unsigned n, unsigned off, int8_t *buf, unsigned len));
// Reference N's line as the screen draws it: COL(user, c, y0, y1) for each column c drawn, at x UI_TRACE_X0 + c, rows
// y0-y1 not clipped; *MID the middle row of column 299 when drawn (its tag's), else UI_REF_NO_TAG. False if its
// points could not all be read.
#define UI_REF_NO_TAG INT16_MIN
bool ui_scope_ref_line(const ui_scope_view_t *v, unsigned n, void (*col)(void *user, int c, int y0, int y1), void *user,
                       int *mid);

// The top bar's trigger level, microvolts at the probe tip ("-1.592kV"); fits trig_level (tests/test_ui.c)
char *ui_scope_level_text(char *out, int64_t uv);

// The timebase without stock's ".0" ("5.0ns": "5ns"); F1's value: the selected channel's V/div and it ("1V 5ns"),
// to two digits where the pair is too wide for a key, the V/div first: "0.5V" for "500mV", "89mV 8.9ms" for 88.8 and 8.88
// F2's: "CH2 DC 10X", without "CH2" when too wide
void ui_scope_time_value(char *out, size_t n, const char *time);
void ui_scope_scale_value(char *out, size_t n, const char *vdiv, const char *time);
void ui_scope_input_value(char *out, size_t n, int ch, const char *coupling, const char *probe);
// The whole frame from V; MENU (may be NULL) drawn over the grid, with its card keys over the footer
void ui_scope_draw(const ui_scope_view_t *v, const ui_menu_t *menu);

#endif
