// The generated font tables (tools/ui_fonts.py): each bits array holds every glyph at the font's full height,
// so glyph g's rows start at g * height * row_bytes (gfx.c) for every glyph the font claims; or it has a map or places.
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

// font_large, stored without its repeats: the map names a row of bits for every glyph and row
static void check_map(const char *name, const gfx_font_t *f, size_t bits_size, size_t map_size, size_t widths_size) {
    size_t glyphs = strlen(f->chars), rows = bits_size / f->row_bytes;
    bool ok = map_size == f->height + glyphs * f->classes && bits_size == rows * f->row_bytes && widths_size == glyphs;
    for (size_t i = 0; ok && i < map_size; i++) ok = f->map[i] < (i < f->height ? f->classes : rows);
    if (!ok) {
        printf("FAIL %s: bits %zu B, map %zu B, %zu widths\n", name, bits_size, map_size, widths_size);
        fails++;
    }
}

// Text fonts, stored without blank rows: place[] walks through all of bits, and a glyph's rows stay inside the height
static void check_place(const char *name, const gfx_font_t *f, size_t bits_size, size_t place_size, size_t widths_size) {
    size_t glyphs = f->chars ? strlen(f->chars) : 0x7F - 0x20 + (size_t)f->extra, at = 0;
    bool ok = place_size == (glyphs + 1) * sizeof f->place[0] && widths_size == glyphs;
    for (size_t g = 0; ok && g < glyphs; g++) {
        size_t rb = (f->widths[g] + 7U) / 8U, next = GFX_PLACE_AT(f->place[g + 1]);
        ok = GFX_PLACE_AT(f->place[g]) == at && next >= at && rb <= f->row_bytes;
        if (ok && next > at) {
            ok = rb > 0 && (next - at) % rb == 0 && GFX_PLACE_TOP(f->place[g]) + (next - at) / rb <= f->height;
        }
        at = next;
    }
    if (!ok || at != bits_size) {
        printf("FAIL %s: bits %zu B, place %zu B, %zu widths\n", name, bits_size, place_size, widths_size);
        fails++;
    }
}

#define CHECK_PLACE(font, p) check_place(#font, &font, sizeof p##_bits, sizeof p##_place, sizeof p##_widths)
#define CHECK_FONT(font, bits, widths) check(#font, &font, sizeof bits, widths)

int main(void) {
    CHECK_FONT(font_fixed_small, fixed_small_bits, 0);
    CHECK_FONT(font_fixed_medium, fixed_medium_bits, 0);
    check_map("font_large", &font_large, sizeof large_bits, sizeof large_map, sizeof large_widths);
    CHECK_PLACE(font_helv_12, helv_12);
    CHECK_PLACE(font_helv_14, helv_14);
    CHECK_PLACE(font_plex_unit, unit);
    if (fails) return 1;
    printf("fonts: ok\n");
    return 0;
}
