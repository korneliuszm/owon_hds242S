// The scope screen's F1-F4 modes (Scale, Position, Trigger, Analyze) and the arrow keys, hardware-free over scope.c.
// Behaviour follows OpenOSC's focus scheme (docs/user-guide.md "Scope keys"); the code is our own.
#ifndef SCOPE_KEYS_H
#define SCOPE_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scope.h"

enum sk_focus { SK_SCALE, SK_POS, SK_TRIG, SK_ANALYZE };  // F1, F2, F3, F4

// The cursors: two time lines (columns, 0-300, 25 per division) and two voltage lines (counts above the centre).
// LINE: 0 T1, 1 T2, 2 T1 and T2 together, 3 V1, 4 V2, 5 V1 and V2 together.
struct sk_cursors {
    bool on;
    uint8_t line;
    int16_t x[2], y[2];
};

void sk_init(void);                 // boot state: Trigger mode, CH1 selected, cursors off
enum sk_focus sk_focus(void);
int sk_channel(void);               // the channel F1/F2 act on, 1 or 2 (CH2 only while it is on)

// F1-F3, F4 while the cursors are on, and the arrows (KEY_*). REP is 0 for a press, n for the nth auto-repeat
// of a held arrow. Returns true if the key was one of them (F4 with the cursors off is not: it opens the Analyze
// menu); TOAST (N bytes) gets the confirmation.
bool sk_key(int key, unsigned rep, uint32_t now, char *toast, size_t n);
// F1, F2, F3 or F4 held (the tap already acted, and is taken back). F1: probe of the selected channel; F2: Home
// view; F3: level 50 % and trigger point to the centre; F4 (cursors on): the tap's step is undone, the caller opens
// the Analyze menu. False for other keys.
bool sk_hold(int key, uint32_t now, char *toast, size_t n);
// Back: closes the cursors (the arrows go back to the mode before). False if they are off.
bool sk_back(char *toast, size_t n);

// What the holds do, also the Analyze menu's actions: both channel positions to 0 and the trigger point to its
// set place (scope_hoff_home; stopped, only the point); the trigger level to the middle of the signal and the point too.
void sk_home_view(char *toast, size_t n);
void sk_level_50(char *toast, size_t n);
int64_t sk_midpoint_uv(double mid_uv, long tip_mv);  // the 50 % level: 0 within half a count, else rounded to uV

const struct sk_cursors *sk_cursors(void);
void sk_cursors_set(bool on);       // on: the arrows move them (Analyze mode); off: the mode before has the arrows
const char *sk_cursor_name(void);   // the selected line: "T1", "T2", "T1+2", "V1", "V2", "V1+2"
unsigned sk_step(unsigned rep);     // positions moved per press or repeat: 1, doubling every 4 repeats up to 25

// Shared with the menus and the screen: probe-aware names, the V/div step (none past 10 mV or 10 V)
int sk_probe_idx(const struct scope_channel *c);                // 0, 1, 2, 3 for 1X, 10X, 100X, 1000X
const char *sk_vdiv_name(const struct scope_channel *c);        // at the probe tip
const char *sk_timebase_name(unsigned tb);  // the menu's name, or a fine one's ("3.47µs", until the next call)
bool sk_vdiv_fine(const struct scope_channel *c);               // between the steps (Channel > Fine)
int64_t sk_tip_uv(const struct scope_channel *c);               // V/div at the probe tip, 25 rows, in microvolts
long sk_range_tip_mv(const struct scope_channel *c);            // the analog range's, 25 counts, in mV
bool sk_vdiv_step(int ch, bool up);                             // the next V/div, or fine one; false at the limit

#endif
