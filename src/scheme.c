#include "scheme.h"

#include <string.h>

#include "hot.h"
#include "ui/gfx.h"

static const uint16_t standard[13] = GFX_PALETTE_STANDARD;
// C0 background, C1 panels, C4 selection, C5 text, C6 labels, C8-CC accent, green, red, violet, pink;
// C2, C3 and C7 are copied from standard (tools/theme_mockup.py draws this table)
static const uint16_t contrast[13] = {
    0x0000, 0x18C3, 0, 0, 0x0011, 0xFFFF, 0xD6BA, 0, 0xFD20, 0x07E0, 0xF800, 0xC81F, 0xF81F,
};

uint16_t scheme_palette[13] = GFX_PALETTE_STANDARD;
static bool contrast_on;

SLOW void scheme_set_contrast(bool on) {
    contrast_on = on;
    memcpy(scheme_palette, on ? contrast : standard, sizeof scheme_palette);
    scheme_palette[2] = standard[2];  // C2, C3, C7: the FPGA's trace and grid colours
    scheme_palette[3] = standard[3];
    scheme_palette[7] = standard[7];
}

bool scheme_contrast(void) { return contrast_on; }
