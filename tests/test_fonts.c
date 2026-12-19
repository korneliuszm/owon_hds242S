// The generated font tables (tools/ui_fonts.py): each bits array holds every glyph at the font's full height,
// so glyph g's rows start at g * height * row_bytes (gfx.c) for every glyph the font claims.
#include <stdio.h>
#include <string.h>

#include "ui/fonts.c"
#include "ui/fonts_text.c"

static int fails;

static void check(const char *name, const gfx_font_t *f, size_t bits_size, size_t widths_size) {
    size_t glyphs = f->chars ? strlen(f->chars) : 0x7F - 0x20 + (size_t)f->extra;
    size_t want = glyphs * f->height * f->row_bytes;
    if (bits_size != want) {
        printf("FAIL %s: bits %zu B, %zu glyphs x %d rows x %d B = %zu B\n", name, bits_size, glyphs, f->height,
               f->row_bytes, want);
        fails++;
    }
    if (f->widths && widths_size != glyphs) {
        printf("FAIL %s: %zu widths for %zu glyphs\n", name, widths_size, glyphs);
        fails++;
    }
}

#define CHECK_FONT(font, bits, widths) check(#font, &font, sizeof bits, widths)

int main(void) {
    CHECK_FONT(font_fixed_small, fixed_small_bits, 0);
    CHECK_FONT(font_fixed_medium, fixed_medium_bits, 0);
    CHECK_FONT(font_large, large_bits, sizeof large_widths);
    CHECK_FONT(font_helv_12, helv_12_bits, sizeof helv_12_widths);
    CHECK_FONT(font_helv_14, helv_14_bits, sizeof helv_14_widths);
    CHECK_FONT(font_plex_unit, unit_bits, sizeof unit_widths);
    if (fails) return 1;
    printf("fonts: ok\n");
    return 0;
}
