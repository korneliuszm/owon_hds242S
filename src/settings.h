// Settings that survive power-off (docs/user-guide.md "Settings kept over power-off"), kept in settings_log.c's log:
// the data flash's ring (none without the chip). Collected from the modules, applied at boot.
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "modes.h"
#include "textwin.h"

// After the modules' own init (scope_init, gen_init, usb_start): their state then is the defaults. Loads the
// stored record, applies it if valid, and returns the screen to boot into (BOOT default without a record).
enum app_mode settings_init(enum app_mode boot);
// Every main-loop pass: notices changes, and writes once nothing has changed for SETTINGS_SAVE_MS and QUIET
// (no key held, no USB reply going out, no power box) allows the flash stall.
void settings_poll(uint32_t now, bool quiet);
void settings_flush(void);     // before power-off: writes a pending change now
void settings_defaults(void);  // System > Restore defaults: applies the boot defaults and stores them at once

// The current settings as key=value lines (SETTINGS.TXT of the USB drive); read from the modules, not from the stored record
void settings_text(struct tw *w);

// :DEBug:DFLASH? text into BUF (512 bytes or more, dflash_report.h): the data flash's state, write times, where the settings live
size_t settings_dflash_report(char *buf, size_t cap);

#define SETTINGS_SAVE_MS 3000U

#endif
