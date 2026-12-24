// The three screens and the switch between them: Mode cycles scope -> meter -> generator -> scope, as stock,
// and :MODe OSC|DMM|AG picks one (stock's names, 0801C3A8). Each switch leaves one screen, then enters the next.
#ifndef MODES_H
#define MODES_H

#include <stdbool.h>
#include <stdint.h>

enum app_mode { MODE_SCOPE, MODE_METER, MODE_GEN, MODE_COUNT };

// After lcd_init, scope_init, gen_init and usb_start: meter lines, then the boot screen entered
void modes_init(enum app_mode boot, const char *version);
void modes_poll(uint32_t now);  // every pass, before the keys: U15 keep-alive, the scope's status and run light
bool modes_draw(uint32_t now);  // every pass, after the keys: the shown screen redraws on change; true: sent
void modes_key(int key, uint32_t now);   // a key's press: to the screen shown (Mode acts at release or hold)
void modes_key_release(int key, unsigned holds, uint32_t now);  // Mode tapped: scope <-> meter; generator -> scope
void modes_key_hold(int key, uint32_t now);  // a key held 1 s: Mode opens the generator (from it the meter); the scope uses F1-F4 and Play
void modes_key_repeat(int key, unsigned n, uint32_t now);  // the nth auto-repeat of a held arrow (keyev.h)
bool modes_run_led(void);                // the Play/Pause light is green now (led.c: its pattern per screen)
bool modes_set(enum app_mode m, uint32_t now);  // false if M is not a mode, or the generator where none is fitted
enum app_mode modes_current(void);
const char *modes_name(enum app_mode m);  // "OSC", "DMM", "AG"
uint16_t modes_palette_cd(void);  // palette entry CD on the screen shown (the scope's Grid setting)
void modes_send_palette(uint16_t cd);  // the colour scheme's C0-CC (scheme.h) and CD to the FPGA
uint32_t modes_ui_state(void);  // the shown screen's menu: depth | editing << 7 | row id << 16; 0 closed
void modes_toast(const char *text, uint32_t now);  // on the screen shown
void modes_toast_behind(const char *text, uint32_t now);  // the same, unless another toast is still up (a progress notice)

// :RUNNing outside the scope: recorded and applied on return (the acquisition stays stopped meanwhile)
void modes_scope_run(bool run);

void modes_scpi_register(void);  // the decode gate (no commands of its own)

#endif
