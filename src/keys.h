// Front-panel key matrix, scanned as stock does so its key codes and numbers apply (bringup-notes section 7).
#ifndef KEYS_H
#define KEYS_H

#include <stdint.h>

#define KEYS_IDLE 0x3FFU

// Stock key numbers, named from the front panel (owner, 2026-11-29, with image 1)
enum {
    KEY_F1 = 1, KEY_F2, KEY_F3, KEY_F4, KEY_MODE, KEY_CH12, KEY_HOR, KEY_BACK, KEY_SYSTEM, KEY_SAVE,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_MEASURE, KEY_AUTO, KEY_TRIG, KEY_PLAY,
    KEY_COMBO_19, KEY_COMBO_20,  // two keys at once, as stock decodes them
};

void keys_init(void);
void keys_tick(void);           // from SysTick, every 1 ms
uint16_t keys_code(void);       // last complete scan, KEYS_IDLE when nothing is pressed
int keys_number(uint16_t code);  // stock key number 1-20, or 0 if unknown

#endif
