// Colour schemes (Settings > System > Colours): the main image's live copy of palette regs C0-CC. Standard is
// gfx.h's; High contrast is black and white with saturated accents (owner, 2026-12-03). C2, C3 and C7 stay stock's in
// both, as the FPGA colours its traces and grid with them. Hardware-free (tests/test_scheme.c); modes.c sends it.
#ifndef SCHEME_H
#define SCHEME_H

#include <stdbool.h>
#include <stdint.h>

extern uint16_t scheme_palette[13];  // what modes_send_palette() writes and screenshots read

void scheme_set_contrast(bool on);  // the caller resends the palette (modes_send_palette)
bool scheme_contrast(void);

#endif
