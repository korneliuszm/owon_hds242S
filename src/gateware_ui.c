#include "gateware_ui.h"

#include "gateware_scpi.h"
#include "gwauto.h"
#include "gwinstall.h"
#include "gwstore.h"
#include "keys.h"
#include "scope_ui.h"

enum box { B_NONE, B_CHOICE, B_FREEHDS, B_STOCK, B_RESULT };
static enum box box;
static bool ran;  // an install was started here: its end is shown (one by SCPI answers INSTall? alone)
static const char *told;  // gateware_ui_tell's, not shown yet
static char text[240];

static const ui_key_t keys_choice[4] = {{"Install", "FreeHDS", 0, true}, {"Restore", "Stock", 0, true}, {0},
                                        {"Dialog", "Cancel", 0, true}};
static const ui_key_t keys_install[4] = {{"FPGA", "Install", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
static const ui_key_t keys_stock[4] = {{"FPGA", "Restore", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
static const ui_key_t keys_load[4] = {{"FPGA", "Load now", 0, true}, {0}, {0}, {"Dialog", "Later", 0, true}};
static const char ask_text[] =
    "It takes a minute or two. Leave\nthe scope on until it is done.\nStock's image is kept, and runs\nif the new one can't. The first\ntime, putting it back is tested.";
static const char stock_text[] = "It takes a minute or two. Leave\nthe scope on until it is done.\nThen it stays until you install\nagain or send a newer image.";

static void show(const char *title, const char *body, enum box b, const ui_key_t *keys) {
    scope_ui_msg(title, body, keys);
    box = b;
}

static char *put(char *p, const char *s) {
    while (*s && p < text + sizeof text - 1) *p++ = *s++;
    *p = 0;
    return p;
}

void gateware_ui_ask(void) {
    static const char *const names[] = {"unknown", "stock", "FreeHDS"};
    struct gws_info i;
    char *p = put(text, "Running: ");
    p = put(p, names[gateware_which()]);
    if (!gws_info(&i)) {
        p = put(p, "\nStored image: none. Send one\nfrom a computer first\n(tools/oscupdate.py fpga.bin).");
    } else {
        char id[9];
        for (int k = 0; k < 8; k++) id[k] = "0123456789ABCDEF"[i.build >> (28 - 4 * k) & 15U];
        id[8] = 0;
        p = put(p, "\nStored image: FreeHDS ");
        p = put(p, id);
    }
    if (gwauto_text()[0]) put(put(p, "\n"), gwauto_text());
    show("FPGA image", text, B_CHOICE, keys_choice);
}

static void start(enum gwi_target t) {
    const char *why = gwauto_start(t);
    ran = !why;
    if (why) show("FPGA image", why, B_RESULT, 0);
}

void gateware_ui_key(int key, uint32_t now) {
    (void)now;
    enum box b = box;
    scope_ui_msg_close();
    box = B_NONE;
    if (b == B_CHOICE && key == KEY_F1) show("Install FreeHDS's image?", ask_text, B_FREEHDS, keys_install);
    else if (b == B_CHOICE && key == KEY_F2) show("Put stock's image back?", stock_text, B_STOCK, keys_stock);
    else if (b == B_FREEHDS && key == KEY_F1) start(GWI_FREEHDS);
    else if (b == B_STOCK && key == KEY_F1) start(GWI_STOCK);
    else if (b == B_RESULT && key == KEY_F1 && ran) (void)gateware_ask_reload();
    if (box == B_NONE) ran = gwi_active();
}

void gateware_ui_tell(const char *t) { told = t; }
bool gateware_ui_writing(void) { return gwi_active() && !gwauto_running(); }
bool gateware_ui_shown(void) { return box != B_NONE; }

// Stock's gateware can't load another image by itself: only switching the scope off does it
void gateware_ui_poll(void) {
    if (told && !ran && box == B_NONE) {
        show("FPGA image", told, B_RESULT, 0);
        told = 0;
        return;
    }
    if (!ran || gwi_active() || box != B_NONE) return;
    struct gwi_status st;
    gwi_status(&st);
    char *p = put(text, st.msg);
    bool off = gateware_which() == GW_STOCK;
    if (st.state == GWI_DONE) put(p, off ? "\nSwitch the scope off and on\nto load it." : "\nThe scope starts over to load\nit.");
    show(st.state == GWI_DONE ? "FPGA image" : "FPGA image failed", text, B_RESULT,
         st.state == GWI_DONE && !off ? keys_load : 0);
    if (st.state != GWI_DONE || off) ran = false;
}
