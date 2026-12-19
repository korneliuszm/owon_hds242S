// Key events from the polled key number: press, hold, repeat, release. Hardware-free (host-tested). Behaviour
// follows OpenOSC's key layer (a hold after 1 s, arrows repeating after 0.4 s every 80 ms); the code is our own.
// keys.c reports the key down at every scan (every 20 ms), idle between presses, so a release is seen too.
#ifndef KEYEV_H
#define KEYEV_H

#include <stdbool.h>
#include <stdint.h>

#define KEYEV_HOLD_MS 1000U         // a key down this long gets one HOLD (arrows repeat instead)
#define KEYEV_REPEAT_FIRST_MS 400U  // an arrow down this long starts repeating,
#define KEYEV_REPEAT_MS 80U         // then every this often
#define KEYEV_RELEASE_MS 30U        // idle (or another key) for this long ends a press: a missed scan is not one
#define KEYEV_INJECT_MS 100U        // default length of an injected press
#define KEYEV_INJECT_MIN_MS 30U
#define KEYEV_INJECT_MAX_MS 10000U
#define KEYEV_KEYS 18               // keys.h numbers 1-18 have names and may be injected

enum keyev_type { KEYEV_NONE, KEYEV_PRESS, KEYEV_HOLD, KEYEV_REPEAT, KEYEV_RELEASE };

typedef struct {
    uint8_t type;       // enum keyev_type
    uint8_t key;        // keys.h number
    bool injected;      // from keyev_inject (USB or SWD), not the panel
    bool muted;         // keyev_cancel'd: the press only woke a dimmed screen (its RELEASE does nothing)
    uint16_t n;         // REPEAT: 1 for the first; RELEASE: the repeats and holds seen
    uint32_t held_ms;   // RELEASE: how long it was down
} keyev_event_t;

typedef struct {
    uint8_t key, pend_key;  // the key down (0: none); a key seen as the last one ended, its PRESS to come
    bool pend_inj, injected, held, muted;
    uint16_t reps;
    uint32_t since, next_at, gone_at;  // press time, next repeat, first poll that did not see the key (0: seen)
    uint8_t inj_key;
    uint32_t inj_until;
} keyev_t;

void keyev_init(keyev_t *k);
// SCAN_KEY: the panel's key now (0 none). Returns true with one event; call again until it returns false.
bool keyev_poll(keyev_t *k, int scan_key, uint32_t now, keyev_event_t *ev);
// A press of KEY for MS (0: KEYEV_INJECT_MS) through the same path; false while an injected one is still down
bool keyev_inject(keyev_t *k, int key, uint32_t ms, uint32_t now);
void keyev_cancel(keyev_t *k);  // no hold or repeat for the press now down (it only woke a dimmed screen)
bool keyev_is_arrow(int key);   // Up, Down, Left, Right: these repeat

// Names for :SYSTem:KEY: F1..F4, MODE, CH12 (CH1/2), HOR, BACK, SYSTEM (MENU), SAVE, UP, DOWN, LEFT, RIGHT,
// MEASURE, AUTO, TRIG (REL), PLAY (HOLD). Case-insensitive; 0 if unknown.
int keyev_by_name(const char *name);

#endif
