// The loader's screens as the loader draws them: built with FLASH_FOR_LOADER, so in its fixed fonts and its own text
// box. Every text must fit its box, with every message the loader can show, read from its sources (LOADER_SRC).
// With a folder as argument the screens are written there as PNGs.
#include <stdio.h>
#include <string.h>

#include "layout.h"
#include "lcd_runs.h"
#include "png_enc.h"
#include "ui/fonts.h"
#include "ui/gfx.h"
#include "ui/loader_screen.h"
#include "ui/widgets.h"

#ifndef FLASH_FOR_LOADER
#error "this test is about the loader's own build"
#endif

static int fails, boxes;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static const char *wanted;  // a text the screen must show whole
static bool seen;

static int spy_text_box(int x, int y, int w, int h, const char *s, const gfx_font_t *f, uint8_t c, int align) {
    boxes++;
    int tw = gfx_text_width(s, f);
    bool fits = tw <= w && f->height <= h && x >= 0 && y >= 0 && x + w <= GFX_W && y + h <= GFX_H;
    for (const char *p = s; *p; p++) fits &= *p >= ' ' && *p <= '~';  // a character without a glyph draws nothing
    if (!fits) {
        printf("FAIL \"%s\": %d x %d in a box of %d x %d at %d,%d\n", s, tw, f->height, w, h, x, y);
        fails++;
    }
    if (wanted && !strcmp(s, wanted)) seen = true;
    return gfx_text_box(x, y, w, h, s, f, c, align);
}

#define gfx_text_box spy_text_box
#include "../src/ui/loader_screen.c"
#include "../src/ui/widgets.c"
#undef gfx_text_box

// The main image's widgets call it; the loader's gfx.c has none, and its linker drops those widgets
int gfx_text_top(int y, int h, const gfx_font_t *f) {
    (void)h, (void)f;
    CHECK(!"called in the loader");
    return y;
}

static uint8_t frame[GFX_FRAME_BYTES];
static const char *out_dir;

static int count(uint8_t c) {
    int n = 0;
    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) n += gfx_get(x, y) == c;
    }
    return n;
}

// Accent pixels inside the progress box's bar
static int bar_fill(void) {
    int n = 0;
    const int x = (GFX_W - UI_PROGRESS_W) / 2 + 18, y = (GFX_H - UI_PROGRESS_H) / 2 + 36;
    for (int j = 0; j < 8; j++) {
        for (int i = 0; i < UI_PROGRESS_W - 36; i++) n += gfx_get(x + i, y + j) == UI_ACCENT;
    }
    return n;
}

static void save(const char *name) {
    static uint8_t file[PNG_FILE_MAX + 2048];
    uint16_t pal[16];
    struct png_enc e;
    size_t n = 0;
    for (unsigned i = 0; i < 16; i++) pal[i] = gfx_rgb565((uint8_t)i);
    png_init(&e, pal);
    for (unsigned r = 0; r < PNG_H; r += PNG_ROWS_PER_PIECE) n += png_rows(&e, frame + r * PNG_ROW_BYTES, PNG_ROWS_PER_PIECE, file + n);
    char path[512];
    snprintf(path, sizeof path, "%s/%s.png", out_dir, name);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    CHECK(fwrite(file, 1, n, f) == n);
    fclose(f);
}

// Draws V over other pixels; SHOWN (may be NULL) must appear whole, in one box
static void draw(const ui_loader_view_t *v, const char *shown, const char *name) {
    wanted = shown;
    seen = false;
    gfx_clear(UI_CLEAR);
    ui_loader_screen(v);
    CHECK(count(UI_CLEAR) == 0);  // every pixel is ours: no FPGA layer under the loader's screen
    int end;
    CHECK(lcd_runs(frame, &end) <= LCD_RUNS_MAX);
    if (shown && !seen) {
        printf("FAIL \"%s\" is not shown whole\n", shown);
        fails++;
    }
    if (out_dir && name) save(name);
}

static void test_states(void) {
    ui_loader_view_t v = {.state = UI_LOADER_IDLE, .version = "loader V999 slot B", .why = "key held at power-on", .can_start = true};
    draw(&v, v.version, "loader-idle");
    CHECK(gfx_get(5, 100) == UI_BG && gfx_get(5, 5) == UI_PANEL);
    CHECK(count(UI_GREEN) > 50 && count(UI_RED) == 0);  // "F1: start the image"
    v.can_start = false;
    v.why = "no committed image";
    draw(&v, v.why, "loader-idle-no-image");
    CHECK(count(UI_GREEN) == 0 && count(UI_RED) > 50);
    v.why = NULL;
    draw(&v, "-", NULL);

    v.state = UI_LOADER_RECEIVING;
    v.length = APP_MAX_512K;  // the longest caption
    char none[40], half[40], all[40];
    snprintf(none, sizeof none, "0 / %u bytes", (unsigned)APP_MAX_512K);
    snprintf(half, sizeof half, "%u / %u bytes", (unsigned)(APP_MAX_512K / 2), (unsigned)APP_MAX_512K);
    snprintf(all, sizeof all, "%u / %u bytes", (unsigned)APP_MAX_512K, (unsigned)APP_MAX_512K);
    draw(&v, none, NULL);
    CHECK(bar_fill() == 0);
    v.received = APP_MAX_512K / 2;
    draw(&v, half, "loader-updating");
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) / 2 * 8);  // the same bar as the power-off box
    v.received = v.length;
    draw(&v, all, NULL);
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) * 8);
    v.length = 0;  // an update not yet announced: no division by zero
    draw(&v, NULL, NULL);
    CHECK(bar_fill() == 0);

    v.state = UI_LOADER_DONE;  // the progress box, full, whatever the counts say
    v.received = v.length = 0;
    draw(&v, "Update done, rebooting", "loader-done");
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) * 8);
    v.state = UI_LOADER_FAILED;
    v.detail = "CRC mismatch after writing";
    draw(&v, v.detail, "loader-failed");
    CHECK(count(UI_RED) > 50);
    v.detail = NULL;
    draw(&v, "Run the update again.", NULL);  // no reason given
}

// Every string literal on the lines of FILE that hold KEY, drawn as the reason of STATE; returns how many
static int test_messages(const char *file, const char *key, uint8_t state) {
    char path[512], line[512];
    int n = 0;
    snprintf(path, sizeof path, "%s/%s", LOADER_SRC, file);
    FILE *f = fopen(path, "r");
    CHECK(f != NULL);
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        char *p = strstr(line, key), *e;
        while (p && (p = strchr(p, '"')) && (e = strchr(p + 1, '"'))) {
            *e = 0;
            ui_loader_view_t v = {.state = state, .version = "loader V27 slot A", .why = p + 1, .detail = p + 1};
            if (p[1]) {
                draw(&v, p + 1, NULL);
                n++;
            }
            p = e + 1;
        }
    }
    fclose(f);
    return n;
}

int main(int argc, char **argv) {
    if (argc > 1) out_dir = argv[1];
    gfx_init(frame);
    test_states();
    // At least today's number of messages: a form this no longer finds must not pass unseen
    CHECK(test_messages("loader.c", " why = ", UI_LOADER_IDLE) >= 4);
    CHECK(test_messages("update.c", "*why = ", UI_LOADER_IDLE) >= 4);
    CHECK(test_messages("update.c", "fail(", UI_LOADER_FAILED) >= 16);
    printf("%s: %d text boxes, %d failures\n", fails ? "FAIL" : "PASS", boxes, fails);
    return fails != 0;
}
