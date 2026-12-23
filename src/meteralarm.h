// The meter's limit alarm: the value in the big digits against a high and a low limit. The limits have a unit, and the
// alarm watches only readings of its quantity (mV and V alike), pausing elsewhere: a limit in volts never judges ohms.
// Hardware-free (tests/test_meteralarm.c); meter_ui.c gives it the reading and the beeper.
#ifndef METERALARM_H
#define METERALARM_H

#include <stdbool.h>
#include <stdint.h>

#define METERALARM_MAX 99999999  // a limit's most, either sign, in thousandths of its unit: 99999.999
#define METERALARM_UNITS 12
#define METERALARM_HYST 5         // digits (of the reading's last place) back inside before it ends
#define METERALARM_REPEAT_MS 3000U  // between its beeps while it lasts
#define METERALARM_GAP_MS 1000U     // at least, however often it starts again

enum meteralarm_mode { METERALARM_OFF, METERALARM_ABOVE, METERALARM_BELOW, METERALARM_OUTSIDE, METERALARM_MODES };
// What the big digits show: enum meter_base's five, the loop's scaled value, or nothing it watches (continuity, diode)
enum meteralarm_qty { METERALARM_V, METERALARM_A, METERALARM_OHM, METERALARM_F, METERALARM_HZ, METERALARM_LOOP, METERALARM_NONE };
// Paused: another quantity or a held reading. Watching: nothing wrong, or no reading (blank, stale; OL but in volts or
// amperes, as open leads read OL in ohms)
enum meteralarm_state { METERALARM_IDLE, METERALARM_PAUSED, METERALARM_WATCH, METERALARM_HIGH, METERALARM_LOW };

// Zeros are the default: off, 0 V
struct meteralarm {
    int32_t high, low;   // thousandths of the unit; Outside takes them in either order
    uint8_t mode, unit;  // enum meteralarm_mode; index into the names below
};

struct meteralarm_in {
    uint8_t qty;       // enum meteralarm_qty
    bool held, live;   // held: by Hold or auto hold; live: a number, fresh
    int8_t over;       // volts or amperes past the range (OL), 1 or -1 by its sign: past every limit on that side
    float value, digit;  // in base units (the loop's: its own); digit: one step of the last place shown
};

extern const char *const meteralarm_mode_names[METERALARM_MODES + 1];
extern const char *const meteralarm_unit_names[METERALARM_UNITS + 1];   // in the UI fonts
extern const char *const meteralarm_scpi_units[METERALARM_UNITS + 1];  // plain ASCII

bool meteralarm_valid(const struct meteralarm *c);
enum meteralarm_qty meteralarm_qty(const struct meteralarm *c);  // its unit's
enum meteralarm_state meteralarm_judge(const struct meteralarm *c, enum meteralarm_state was, const struct meteralarm_in *in);

// When to beep: true starts one now. BUSY, another sound playing, puts it off, so it never cuts one short
struct meteralarm_beep {
    bool on, beeped;  // in alarm at the last call; the beep of this alarm is out
    bool any;         // LAST is set
    uint32_t last;
};
bool meteralarm_beep(struct meteralarm_beep *b, enum meteralarm_state s, bool busy, uint32_t now);

#endif
