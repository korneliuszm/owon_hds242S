// frame.c against a fake lcd.c: one LCD_WRITE pair a frame, every row once and in order, the service only between
// bands, the overlay on top, and the picture equal to the same paint into a whole frame.
#include <stdio.h>
#include <string.h>

#include "frame.h"
#include "lcd.h"
#include "ui/fonts.h"
#include "ui/gfx.h"

static int failures, checks;
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            failures++;                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                           \
    } while (0)

static uint8_t sent[GFX_FRAME_BYTES], whole[GFX_FRAME_BYTES];
static unsigned at, begins, ends, services, service_at[8];
static bool open;

void lcd_frame_begin(void) {
    begins++;
    open = true;
    at = 0;
}
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) {
    CHECK(open);
    CHECK(at + bytes <= sizeof sent);
    if (open && at + bytes <= sizeof sent) memcpy(sent + at, rows, bytes);
    at += bytes;
}
void lcd_frame_end(void) {
    ends++;
    open = false;
}
uint8_t *lcd_frame(void) { return 0; }
void lcd_flush(void) {}

static void service(void) {
#ifdef BOARD_HDS242S_V12
    if (!open) return;  // the V12 counting pass ahead of the frame (frame.c count_frame) serves between its bands too
#endif
    CHECK(open);  // inside the frame, between bands
    if (services < 8) service_at[services] = at;
    services++;
}
static uint32_t clock_now;
static uint32_t cycles(void) { return clock_now += 120000; }

// Text, lines and a clip that cross band edges (rows 47/48, 95/96 ...), as the screens draw them
static void paint(void) {
    gfx_clear(UI_BG);
    gfx_fill(10, 40, 100, 20, UI_PANEL);
    gfx_text(13, 42, "Edge 47|48", &font_medium, UI_TEXT);
    gfx_text_scaled(150, 85, "96", &font_large, UI_ACCENT, 2);
    gfx_line(0, 0, GFX_W - 1, GFX_H - 1, UI_PINK);
    gfx_rect(200, 130, 100, 60, UI_FRAME);
    gfx_clip(205, 140, 90, 7);
    gfx_text(205, 137, "clipped across 144", &font_small, UI_WHITE);
    gfx_clip_reset();
    gfx_text_box(0, 186, GFX_W, 12, "centred over 191|192", &font_small, UI_GREEN, GFX_CENTRE);
}
static void overlay(void) { gfx_fill(60, 100, 200, 40, UI_RED); }
static void both(void) {
    paint();
    gfx_clip_reset();
    overlay();
}

int main(void) {
    static uint8_t full[GFX_FRAME_BYTES];
    gfx_init(full);
    paint();
    memcpy(whole, full, sizeof whole);

    struct frame_hw hw = {service, cycles, 120};
    CHECK(!frame_ready());
    frame_init(&hw);
    CHECK(frame_ready());
    frame_send(paint);
    CHECK(begins == 1 && ends == 1 && !open);
    CHECK(at == GFX_FRAME_BYTES);
    CHECK(!memcmp(sent, whole, sizeof sent));
    CHECK(services == GFX_H / FRAME_BAND_ROWS - 1);  // between bands, not before the first or after the last
    for (unsigned i = 0; i < services && i < 8; i++) CHECK(service_at[i] == (i + 1) * FRAME_BAND_ROWS * (GFX_W / 2));
    CHECK(frame_us() == 1000);  // the start and end reads are 120,000 cycles apart, at 120 a microsecond

    gfx_init(full);  // the overlay over the same paint
    both();
    memcpy(whole, full, sizeof whole);
    frame_overlay(overlay);
    frame_resend();
    CHECK(begins == 2 && !memcmp(sent, whole, sizeof sent));
    frame_overlay(NULL);
    frame_resend();
    gfx_init(full);
    paint();
    CHECK(!memcmp(sent, full, sizeof sent));

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
