#include "power_ui.h"

#include "frame.h"
#include "gen_ui.h"
#include "meter_ui.h"
#include "modes.h"
#include "scope_ui.h"
#include "ui/widgets.h"

#define SHOW_AFTER_MS 250U  // a short press (a tap) shows nothing

static bool shown;
static uint32_t since, last_flush;
static const char *box_title;
static int box_permille;

static void box(void) { ui_progress_box(box_title, box_permille, "release to cancel"); }

// The box goes over the last screen drawn, painted again with it in every band
static void draw(const char *title, int permille) {
    box_title = title;
    box_permille = permille;
    frame_overlay(box);
    frame_resend();
}

bool power_ui_poll(bool held, uint32_t now, uint32_t hold_ms) {
    if (!held) {
        if (shown) {
            shown = false;
            frame_overlay(NULL);
            enum app_mode m = modes_current();  // only the shown screen: the others redraw on entry
            if (m == MODE_SCOPE) scope_ui_redraw();
            else if (m == MODE_METER) meter_ui_redraw();
            else gen_ui_redraw();
        }
        since = now;
        return false;
    }
    uint32_t t = now - since;
    if (t >= hold_ms) return true;
    if (t >= SHOW_AFTER_MS && (!shown || now - last_flush >= 100U)) {
        draw("Hold to power off", (int)(t * 1000U / hold_ms));
        shown = true;
        last_flush = now;
    }
    return false;
}

void power_ui_final(const char *title) { draw(title, -1); }
bool power_ui_shown(void) { return shown; }
