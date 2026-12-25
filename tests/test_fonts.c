// The generated font tables (tools/ui_fonts.py): each bits array holds every glyph at the font's full height,
// so glyph g's rows start at g * height * row_bytes (gfx.c) for every glyph the font claims; font_large, stored
// without its repeats, has a map that names a row of its bits for every glyph and row.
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

static void check_map(const char *name, const gfx_font_t *f, size_t bits_size, size_t map_size, size_t widths_size) {
    size_t glyphs = strlen(f->chars), rows = bits_size / f->row_bytes;
    bool ok = map_size == f->height + glyphs * f->classes && bits_size == rows * f->row_bytes && widths_size == glyphs;
    for (size_t i = 0; ok && i < map_size; i++) ok = f->map[i] < (i < f->height ? f->classes : rows);
    if (!ok) {
        printf("FAIL %s: bits %zu B, map %zu B, %zu widths\n", name, bits_size, map_size, widths_size);
        fails++;
    }
}

#define CHECK_FONT(font, bits, widths) check(#font, &font, sizeof bits, widths)

int main(void) {
    CHECK_FONT(font_fixed_small, fixed_small_bits, 0);
    CHECK_FONT(font_fixed_medium, fixed_medium_bits, 0);
    check_map("font_large", &font_large, sizeof large_bits, sizeof large_map, sizeof large_widths);
    CHECK_FONT(font_helv_12, helv_12_bits, sizeof helv_12_widths);
    CHECK_FONT(font_helv_14, helv_14_bits, sizeof helv_14_widths);
    CHECK_FONT(font_plex_unit, unit_bits, sizeof unit_widths);
    if (fails) return 1;
    printf("fonts: ok\n");
    return 0;
}
