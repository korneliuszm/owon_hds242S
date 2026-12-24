// The scope's side of the reference waveforms (refs.c keeps them): Save takes a channel's screen readout and the
// settings it was taken at, which references show, the source of the menu's Save, and the :REFerence commands.
#ifndef REFS_APP_H
#define REFS_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "refs.h"
#include "ui/scope_screen.h"

// Reference N (0-3) from channel CH's screen, then shown. Uses the record buffer: the caller checks it is free
// (res_record_may_read) unless it runs inside a command.
enum ref_result refs_app_save(unsigned n, int ch);
enum ref_result refs_app_clear(unsigned n);   // and hidden
// "Saved R1: CH1 1V 100us", "R1: busy, try again", ...; BUF of 32 bytes
void refs_app_text(char *buf, unsigned n, enum ref_result r, bool saved);

int refs_app_source(void);  // 1 or 2: the menu's Save and :REFerence<n>:SAVE without a channel
void refs_app_set_source(int ch);
bool refs_app_shown(unsigned n);  // asked to show (it may be empty: then not drawn)
void refs_app_show(unsigned n, bool on);
uint8_t refs_app_mask(void);  // shown and holding a trace: bit n
// Follow: drawn at its channel's V/div and position now (it was taken at its own); Fixed: where it was seen
bool refs_app_follows(unsigned n);
void refs_app_set_follow(unsigned n, bool on);
// How to draw reference N's counts C: TO + (C - FROM) * GAIN (1, 0, 0 when empty, or fixed and taken at a step's V/div)
void refs_app_scale(unsigned n, float *gain, int16_t *from, int16_t *to);
// The settings record's value: bits 0-3 shown, 4-7 follow, bit 8 source CH2
uint16_t refs_app_state(void);
void refs_app_restore(uint16_t v);

// Under our gateware the first shown references (scope_ref_slots: two) go to its slots, drawn below the frame over the
// traces as the MCU draws the others in it (in V: ref_below and ref_tag_y); a slot is loaded when what it shows
// changes. Under stock's, nothing. From the scope screen's fill, which runs only while it may draw (res_may_draw).
void refs_app_layer(ui_scope_view_t *v);
void refs_app_layer_forget(void);  // the slots' contents not known (entering the scope screen): load them again

void refs_scpi_register(void);  // :REFerence:SOURce, :REFerence<n>:SAVE|CLEar|DISPlay|FOLLow|DATA?|SETup?

#endif
