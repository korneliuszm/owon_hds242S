// Self calibration's dialogs on the scope screen (System > Self calibration), split from scope_ui.c (review section 3):
// prompts and results in the scope screen's message box, the run in its progress box
#include "selfcal_ui.h"

#include "keys.h"
#include "scope.h"
#include "scope_ui.h"
#include "selfcal.h"
#include "ui/widgets.h"

enum sc_ui { SCU_NONE, SCU_ASK_ZERO, SCU_ASK_IMAGE, SCU_ASK_RESET, SCU_TEXT };
static enum sc_ui scu;
static bool scu_ui_run;  // the run was started from the menu: it goes on to the next step and shows the results
static char sc_text[420];
static const ui_key_t keys_zero[4] = {{"Start", "Zero", 0, true}, {"Skip", "Step 1", 0, true}, {0}, {"Back", "Quit", 0, true}};
static const ui_key_t keys_image[4] = {{"Start", "Image", 0, true}, {"Skip", "Step 2", 0, true}, {0}, {"Back", "Quit", 0, true}};
static const ui_key_t keys_reset[4] = {{"Reset", "Trims", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
static const char zero_text[] = "Disconnect both inputs. No cable\nfrom Gen Out (its off level is\nnot 0 V). Best: a 50 ohm\nterminator on each BNC, or each\nprobe tip on its ground clip.";
static const char image_text[] = "Connect Gen Out to CH1 with a\nBNC cable (a 50 ohm feed-\nthrough on the cable is fine).";
static const char reset_text[] = "The zero and image trims go\nback to zero (stock's values).";

static void sc_show(const char *title, const char *text, enum sc_ui kind, const ui_key_t *keys) {
    scope_ui_msg(title, text, keys);
    scu = kind;
}

void selfcal_ui_ask(void) { sc_show("Self calibration 1/2", zero_text, SCU_ASK_ZERO, keys_zero); }
static void sc_ask_image(void) { sc_show("Self calibration 2/2", image_text, SCU_ASK_IMAGE, keys_image); }
void selfcal_ui_reset_ask(void) { sc_show("Reset trims?", reset_text, SCU_ASK_RESET, keys_reset); }

static void sc_put(size_t *n, const char *s) {
    for (; *s && *n + 1 < sizeof sc_text; s++) sc_text[(*n)++] = *s;
}

static void sc_cell(size_t *n, const char *s, bool first) {  // ui_msgbox's table: tab-separated cells
    if (!first) sc_put(n, "\t");
    sc_put(n, s);
}

// Per range: the offset each channel's zero trim removes (mV at the BNC, from the trim and the DAC's size), the 5A trim
// (c: copied from a neighbour, *: at its limit) and the image after it (dB below the tone), from this run if any
void selfcal_ui_results(void) {
    const struct ilv_cal *t = scope_ilv();
    const struct selfcal_report *rp = selfcal_report();
    size_t n = 0;
    sc_text[0] = 0;
    sc_cell(&n, "Range", true);
    sc_cell(&n, "CH1mV", false);
    sc_cell(&n, "CH2mV", false);
    sc_cell(&n, "5A", false);
    sc_cell(&n, "dB", false);
    for (int r = 0; r < ILV_RANGES; r++) {
        char cell[14];
        sc_put(&n, "\n");
        sc_cell(&n, scope_range_name(r), true);
        for (int ch = 1; ch <= 2; ch++) {
            float dpc = scope_dac_per_count(ch, r);
            long uv = dpc > 0 ? selfcal_offset_uv(t->r[r].zero[ch - 1], dpc, scope_range_mv(r)) : 0;
            sc_cell(&n, ui_fmt_fixed(cell, (int32_t)(uv / 100), 1), false);
        }
        char *o = ui_fmt_fixed(cell, t->r[r].d5a, 0);
        while (*o) o++;
        if (rp->r[r].flags & SCR_COPIED) *o++ = 'c';
        if (rp->r[r].flags & SCR_LIMIT) *o++ = '*';
        *o = 0;
        sc_cell(&n, cell, false);
        sc_cell(&n, rp->r[r].flags & SCR_IMAGE ? ui_fmt_fixed(cell, rp->r[r].db_after, 1) : "--", false);
    }
    sc_show("Trim results", sc_text, SCU_TEXT, 0);
}

static void sc_failed(const char *title) { sc_show(title, selfcal_message(), SCU_TEXT, 0); }

bool selfcal_ui_start(enum selfcal_step step, uint32_t now, bool from_menu) {
    if (!selfcal_start(step, now)) {
        if (from_menu) sc_failed("Self calibration stopped");
        return false;
    }
    scu_ui_run = from_menu;
    scope_ui_toast_clear();
    return true;
}

// A key at one of the prompts: F1 does what it offers, F2 skips the step, anything else quits
static void ask_key(int key, uint32_t now) {
    enum sc_ui s = scu;
    scope_ui_msg_close();
    scu = SCU_NONE;
    if (s == SCU_ASK_ZERO) {
        if (key == KEY_F1) selfcal_ui_start(SELFCAL_ZERO, now, true);
        else if (key == KEY_F2) sc_ask_image();
    } else if (s == SCU_ASK_IMAGE) {
        if (key == KEY_F1) selfcal_ui_start(SELFCAL_IMAGE, now, true);
        else if (key == KEY_F2) selfcal_ui_results();
    } else if (s == SCU_ASK_RESET && key == KEY_F1) {
        selfcal_reset_trims();
        scope_ui_toast("Trims reset to zero", now);
    }
}

// A run ended (by itself): from the menu it leads to the next prompt or the results, else only a toast
void selfcal_ui_finished(uint32_t now) {
    bool ok = selfcal_state() == SELFCAL_DONE;
    bool zero = selfcal_step_now() == SELFCAL_ZERO;
    if (!scu_ui_run) {
        scope_ui_toast(ok ? "Self calibration done" : "Self calibration failed", now);
    } else if (!ok) {
        sc_failed("Self calibration stopped");
    } else if (zero) {
        sc_ask_image();
    } else {
        selfcal_ui_results();
    }
    scu_ui_run = false;
}

bool selfcal_ui_shown(void) { return scu != SCU_NONE; }

// Results close on any key; at a prompt F1 does what it offers, F2 skips the step, anything else quits
void selfcal_ui_key(int key, uint32_t now) {
    if (scu == SCU_TEXT) {
        scope_ui_msg_close();
        scu = SCU_NONE;
    } else {
        ask_key(key, now);
    }
}

void selfcal_ui_cancelled(void) { scu_ui_run = false; }
