#include "sysmenu.h"

#include <string.h>

#include "beep.h"
#include "board.h"
#include "clock.h"
#include "hot.h"
#include "keys.h"
#include "loader_mgr.h"
#include "modes.h"
#include "powermgr.h"
#include "scheme.h"
#include "settings.h"
#include "ui/menu_scope.h"
#include "ui/widgets.h"

const char sysmenu_defaults_text[] = "All settings go back to their\nfactory values; the generator\noutput turns off.";

static char about[128], loaders[40];
static uint32_t about_sec;  // the local second the text shows
static const char *msg_title, *msg_text, *version;
static bool confirm;  // the box asks Restore defaults: F1 does it, any other key cancels

void sysmenu_init(const char *v) { version = v; }

// The date and time (local, with the offset) as of now; the loader line as of the box's opening
SLOW static void about_build(void) {
    char when[CLOCK_NOW_TEXT];
    uint32_t now = board_millis();
    about_sec = clock_local_now(now);
    if (!clock_now_text(when, now)) strcpy(when, "No date or time set");
    const char *parts[] = {"FreeHDS ", version, "\n", loaders, "\nScope, meter, generator\nGPL-3.0, no warranty\n",
                           when};
    unsigned n = 0;
    for (unsigned p = 0; p < 6; p++) {
        for (const char *s = parts[p]; *s && n + 1 < sizeof about; s++) about[n++] = *s;
    }
    about[n] = 0;
}

const char *sysmenu_about(void) {  // at each opening: the slots are read again (a CRC of both, once)
    loader_mgr_about(loaders, sizeof loaders);
    about_build();
    return about;
}

bool sysmenu_get(uint16_t id, int32_t *v) {
    switch (id) {
    case UI_SYS_BRIGHTNESS: *v = powermgr_brightness(); return true;
    case UI_SYS_DIM: *v = powermgr_dim(); return true;
    case UI_SYS_AUTOOFF: *v = powermgr_autooff(); return true;
    case UI_SYS_BEEP: *v = beep_enabled(); return true;
    case UI_SYS_WAKE: *v = powermgr_wake(); return true;
    case UI_SYS_SCHEME: *v = scheme_contrast(); return true;
    default: return false;
    }
}

void sysmenu_set_scheme(bool contrast) {  // the panel shows it at once: the palette is the FPGA's
    scheme_set_contrast(contrast);
    modes_send_palette(modes_palette_cd());
}

SLOW bool sysmenu_set(uint16_t id, int32_t v) {
    switch (id) {
    case UI_SYS_BRIGHTNESS: powermgr_set_brightness((int)v); return true;
    case UI_SYS_DIM: powermgr_set_dim((int)v); return true;
    case UI_SYS_AUTOOFF: powermgr_set_autooff((int)v); return true;
    case UI_SYS_BEEP: beep_set(v != 0); return true;
    case UI_SYS_WAKE: powermgr_set_wake((int)v); return true;
    case UI_SYS_SCHEME: sysmenu_set_scheme(v != 0); return true;
    default: return false;
    }
}

SLOW bool sysmenu_action(uint16_t id) {
    if (id != UI_SYS_ABOUT && id != UI_SYS_DEFAULTS) return false;
    confirm = id == UI_SYS_DEFAULTS;
    msg_title = confirm ? "Restore defaults?" : "About";
    msg_text = confirm ? sysmenu_defaults_text : sysmenu_about();
    return true;
}

bool sysmenu_about_tick(const char *shown) {
    if (shown != about || clock_local_now(board_millis()) == about_sec) return false;
    about_build();
    return true;
}

bool sysmenu_msg_shown(void) { return msg_title != 0; }
bool sysmenu_msg_tick(void) { return msg_title && sysmenu_about_tick(msg_text); }

void sysmenu_msg_close(void) {
    msg_title = 0;
    confirm = false;
}

int sysmenu_msg_key(int key) {
    if (!msg_title) return SYSMENU_KEY_FREE;
    msg_title = 0;
    bool restore = confirm && key == KEY_F1;
    confirm = false;
    if (!restore) return SYSMENU_KEY_CLOSED;
    settings_defaults();
    return SYSMENU_KEY_RESTORED;
}

void sysmenu_msg_draw(void) {
    if (!msg_title) return;
    ui_msgbox(msg_title, msg_text, UI_ACCENT);
    if (confirm) {
        ui_key_t k[4] = {{"Defaults", "Restore", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
        ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, -1);
    }
}
