#include "loader_screen.h"

#include <string.h>

#include "fonts.h"
#include "gfx.h"
#include "widgets.h"

static void line(int y, const char *text, const gfx_font_t *f, uint8_t colour) {
    gfx_text_box(16, y, GFX_W - 32, 14, text, f, colour, GFX_LEFT);
}

static void idle(const ui_loader_view_t *v) {
    line(34, "Stayed in the loader:", &font_small, UI_MUTED);
    line(48, v->why && v->why[0] ? v->why : "-", &font_medium, UI_TEXT);
    line(78, "Waiting for an update", &font_medium, UI_TEXT);
    line(96, "oscupdate.py over USB, or --ble", &font_small, UI_MUTED);
    gfx_fill(16, 128, GFX_W - 32, 1, UI_FRAME);
    if (v->can_start) {
        line(142, "F1: start the image", &font_medium, UI_GREEN);
    } else {
        line(142, "No intact image: update it to continue", &font_medium, UI_RED);
    }
    line(162, "Hold the power key: switch off", &font_medium, UI_TEXT);
}

// "20480 / 140924 bytes"
static char *caption(char *out, uint32_t received, uint32_t length) {
    char a[14], b[14];
    ui_fmt_fixed(a, (int32_t)received, 0);
    ui_fmt_fixed(b, (int32_t)length, 0);
    char *o = out;
    for (const char *p = a; *p;) *o++ = *p++;
    for (const char *p = " / "; *p;) *o++ = *p++;
    for (const char *p = b; *p;) *o++ = *p++;
    for (const char *p = " bytes"; *p;) *o++ = *p++;
    *o = 0;
    return out;
}

void ui_loader_screen(const ui_loader_view_t *v) {
    gfx_fill(0, 0, GFX_W, GFX_H, UI_BG);
    gfx_fill(0, 0, GFX_W, UI_STATUS_H, UI_PANEL);
    gfx_text_box(8, 0, 150, UI_STATUS_H, "FreeHDS", &font_medium, UI_ACCENT, GFX_LEFT);
    gfx_text_box(GFX_W - 168, 0, 160, UI_STATUS_H, v->version, &font_medium, UI_TEXT, GFX_RIGHT);
    switch (v->state) {
    case UI_LOADER_RECEIVING: {
        char cap[40];
        int permille = v->length ? (int)(v->received * 1000U / v->length) : 0;
        ui_progress_box("Updating", permille, caption(cap, v->received, v->length));
        gfx_text_box(0, GFX_H / 2 + UI_PROGRESS_H / 2 + 10, GFX_W, 14, "Do not switch off", &font_small, UI_MUTED, GFX_CENTRE);
        break;
    }
    case UI_LOADER_DONE:  // the same box at 100 %: a separate screen only flashed before the image started
        ui_progress_box("Updating", 1000, "Update done, rebooting");
        break;
    case UI_LOADER_FAILED: {
        char text[64] = "";
        strncat(text, v->detail ? v->detail : "", 40);
        strcat(text, "\nRun the update again.");
        ui_msgbox("Update failed", text, UI_RED);
        break;
    }
    default:
        idle(v);
    }
}
