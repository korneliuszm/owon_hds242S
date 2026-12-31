// The multimeter screen, drawn from a view the application fills: status bar (red in current mode), state row, the
// digits with a unit column, Min/Avg/Max, the trend when shown, one-line soft keys. Hardware-free.
#ifndef UI_METER_SCREEN_H
#define UI_METER_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

#include "widgets.h"

enum { UI_LINK_STARTING, UI_LINK_OK, UI_LINK_STALLED, UI_LINK_DOWN };  // meter.c's enum meter_link order

// Plain data; pointers only to static strings, so views compare by their bytes (gfx_view_hash; clear it before filling)
typedef struct {
    char func[10];         // status-bar tag: "DC V", "AC mA", "OHM", "CLAMP AC"...
    bool big;              // no trend graph, the reading larger
    bool current;          // a current path is selected: red status bar, reading in red
    const char *jack;      // in current: the jack to use ("A jack") in the state row; NULL for none
    bool have_frame;       // range and autorange below are known
    bool autorange;
    bool ranged;           // the function has ranges to choose: AUTO or MANUAL is shown
    char range[12];        // "20V", "2k" UI_OHM; "" in diode and continuity
    bool hold, rel, usb;
    bool ble;  // a BLE host sent a command lately (blue)
    bool rec;              // the meter log runs
    bool autohold, held;   // auto hold is on (waiting for a steady reading); and a reading is held
    bool hv;               // the voltage warning (meterfmt_hazard): the high-voltage mark
    uint8_t hv_colour;     // the digits' and unit's colour while it shows; 0 unchanged (White)
    uint8_t alarm;         // the limit alarm (enum meteralarm_state): its tag, and the reading's colour in alarm
    uint8_t link;          // UI_LINK_*
    int battery;           // percent, < 0 unknown
    bool battery_low;      // below the warning threshold: the icon in red
    bool battery_charging; // PB0 low: a bolt on the icon
    bool have;             // a reading is shown
    bool ol;
    char reading[14];      // "-2.948", "OL"
    char unit[10];         // "mV", "k" UI_OHM
    char rel_ref[16];      // reference while REL is on, e.g. "1.234V"
    char live[20];         // big view, while a reading is held: the live one, with its unit only if another; "" for none
    char limits[32];       // the limit alarm's: ">5V", "<0.5 >5V"; "" for none
    char dbm[20];          // AC V and AC mV with Meter > dBm on: "-12.3dBm", "-12.3dBm 600" UI_OHM; "" for none
    char loop[32];         // the 4-20 mA loop: "122.0" UI_DEGREE "F 50.0%", "50.0% LOW", "OPEN"; "" for none
    char clamp[16];        // a current clamp's factor, "100mV/A"; "" for none
    uint8_t batt;          // the battery test (battest.h) in place of the reading: enum battest_state + 1; 0 off
    uint8_t batt_percent;  // its bar
    const char *batt_kind; // what it is by its voltage, "" unknown
    char batt_volts[12];   // "1.52 V"; "" while it waits
    const char *note;      // a note under the reading: "SETTLING", "FAILED", "MISMATCH" (only with -DMETER_NOTES); NULL for none
    uint8_t note_colour;
    char min[16], max[16], avg[16];  // in the reading's unit, left out, and decimals, up to five digits (meter_ui.c stat)
    uint32_t n;            // readings counted: N in the trend view; 0 mutes Min, Avg and Max
    uint32_t frames, bad;  // frame counts: shown in the debug line only
    ui_trend_t trend;      // recent readings (trend.n == 0: none yet)
    uint32_t trend_seq;    // changes with the trend's contents, so the view hash sees them
    bool debug;            // show the frame count and the raw frame
    char frame_hex[28];    // the latest frame's 9 bytes
    const char *key_title[4];
    const char *key_value[4];
    int8_t key_sel;        // soft key of the function shown, -1 none
    char toast[32];        // "" for none
} ui_meter_view_t;

void ui_meter_draw(const ui_meter_view_t *v);

bool ui_meter_shows_live(const ui_meter_view_t *v);  // whether V's state row has room for its live reading

// Meter text in the UI fonts: "OHM" and the UTF-8 ohm sign become UI_OHM, a 'u' prefix UI_MICRO
void ui_meter_text(char *out, int cap, const char *in);
// |VALUE| (base units) against a range label's full scale ("20V", "2kΩ", "200mA", "2uF"), 0-1000; -1 unknown
int ui_meter_permille(float value, const char *range_label);

#endif
