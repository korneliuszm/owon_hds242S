// scheme.c: Standard is gfx.h's palette, High contrast keeps the FPGA's colours (C2, C3, C7) and gives every text
// colour at least WCAG's 7:1 against the surfaces it is drawn on (4.5:1 for the muted labels).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "scheme.h"
#include "ui/gfx.h"

static int failures, checks;
#define CHECK(c, ...)                                                          \
    do {                                                                       \
        checks++;                                                              \
        if (!(c)) {                                                            \
            failures++;                                                        \
            fprintf(stderr, "FAIL %s:%d: %s ", __FILE__, __LINE__, #c);        \
            fprintf(stderr, " " __VA_ARGS__);                                  \
            fprintf(stderr, "\n");                                             \
        }                                                                      \
    } while (0)

static double lum(uint16_t c) {  // WCAG relative luminance of an RGB565 colour
    double ch[3] = {(c >> 11 & 31) / 31.0, (c >> 5 & 63) / 63.0, (c & 31) / 31.0}, w[3] = {0.2126, 0.7152, 0.0722}, y = 0;
    for (int i = 0; i < 3; i++) y += w[i] * (ch[i] <= 0.04045 ? ch[i] / 12.92 : pow((ch[i] + 0.055) / 1.055, 2.4));
    return y;
}

static double ratio(uint8_t fg, uint8_t bg) {
    double a = lum(scheme_palette[fg - UI_BG]), b = lum(scheme_palette[bg - UI_BG]);
    return a > b ? (a + 0.05) / (b + 0.05) : (b + 0.05) / (a + 0.05);
}

int main(void) {
    CHECK(!scheme_contrast() && memcmp(scheme_palette, gfx_palette, sizeof scheme_palette) == 0, "boot: Standard");
    scheme_set_contrast(true);
    CHECK(scheme_contrast());
    for (uint8_t v = UI_CH1; v <= UI_FRAME; v++) {
        if (v == UI_CH1 || v == UI_CH2 || v == UI_FRAME) CHECK(scheme_palette[v - UI_BG] == gfx_palette[v - UI_BG], "value %u", v);
    }
    CHECK(scheme_palette[UI_BG - UI_BG] == 0x0000 && scheme_palette[UI_TEXT - UI_BG] == 0xFFFF);
    static const uint8_t surfaces[] = {UI_BG, UI_PANEL, UI_SELECT};
    for (unsigned s = 0; s < sizeof surfaces; s++) {
        CHECK(ratio(UI_TEXT, surfaces[s]) >= 7.0, "text on %u: %.1f", surfaces[s], ratio(UI_TEXT, surfaces[s]));
        CHECK(ratio(UI_MUTED, surfaces[s]) >= 4.5, "muted on %u: %.1f", surfaces[s], ratio(UI_MUTED, surfaces[s]));
    }
    static const uint8_t accents[] = {UI_ACCENT, UI_GREEN, UI_RED, UI_VIOLET, UI_PINK, UI_CH1, UI_CH2};
    for (unsigned a = 0; a < sizeof accents; a++) {
        CHECK(ratio(accents[a], UI_BG) >= 4.5, "value %u on the background: %.1f", accents[a], ratio(accents[a], UI_BG));
    }
    CHECK(ratio(UI_ACCENT, UI_SELECT) >= 4.5, "the selected value: %.1f", ratio(UI_ACCENT, UI_SELECT));
    scheme_set_contrast(false);
    CHECK(!scheme_contrast() && memcmp(scheme_palette, gfx_palette, sizeof scheme_palette) == 0, "back to Standard");
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
