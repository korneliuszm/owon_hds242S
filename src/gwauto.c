#include "gwauto.h"

#include <stddef.h>

#include "crc32.h"
#include "dataflash.h"
#include "fpgaflash.h"
#include "gwstore.h"

#define PIECE 256U
#define PIECES 4U  // of the primary slot summed in one poll: about 1.5 ms of SPI

enum phase {
    A_SETTLE,  // until DUE, then the stored image is looked at
    A_SUM,     // the primary slot summed: is it there already?
    A_WAIT,    // it isn't: installed as soon as nothing speaks against it
    A_RUN,
    A_RELOAD,  // installed from ours: loaded at a quiet moment
    A_OFF,     // nothing to do until an image is stored or the hold ends
};

static struct state {
    const struct gwa_hw *hw;
    bool power_on, seen, held, look, storing, manual;
    bool loaded, unreadable;  // the choice, read from the data flash
    bool watch, dark, summing;  // after a power-on: does anything answer?
    unsigned asks;
    enum phase phase;
    uint32_t due, ask, held_crc;  // the image stored when the choice was made: a newer one ends it
    struct gws_info img;
    uint32_t at, sum;
    const char *text;
} A = {.text = ""};

static const char finish_text[] = "Switch off and on to finish";
static const char dark_text[] = "New FPGA image did not start";

void gwauto_init(const struct gwa_hw *hw, bool power_on) {
    A = (struct state){.hw = hw, .power_on = power_on, .watch = power_on, .text = ""};
}

static void load(void) {
    if (A.loaded) return;
    enum gws_choice c = gws_choice(&A.held_crc);
    A.held = c != GWS_AUTO;
    A.unreadable = c == GWS_UNREADABLE;
    A.loaded = df_info()->state == DF_READY;  // opened after the first commands may come
}

bool gwauto_held(void) {
    load();
    return A.held;
}
bool gwauto_running(void) { return A.phase == A_RUN; }
const char *gwauto_text(void) { return A.text; }

bool gwauto_hold(bool held) {
    struct gws_info i;
    uint32_t crc = gws_info(&i) ? i.crc : 0U;
    load();
    if (held) A.power_on = A.watch = false;  // the flash may no longer hold what it started with
    if (A.held && !held && A.seen) A.look = true;
    if (held && !A.held) A.held_crc = crc;
    if (!held) A.unreadable = false;
    A.held = held;
    A.loaded = true;
    return gws_choose(held, crc);
}

const char *gwauto_start(enum gwi_target t) {
    const char *why = gwi_start(t);
    // Only a sum has begun: nothing is written before the choice is. Stock's unsaved: said (release review)
    if (!why && !gwauto_hold(t == GWI_STOCK) && t == GWI_STOCK) A.text = "Stock not kept after power-off";
    return why;
}

static void settle(uint32_t now, uint32_t ms) {
    A.phase = A_SETTLE;
    A.due = now + ms;
    A.text = "";
}

static void off(const char *text) {
    A.phase = A_OFF;
    A.text = text;
}

// A lasting refusal, said once for this image and not at every start
static void refuse(enum gws_note n, const char *text) {
    off(text);
    if (gws_noted(A.img.crc, n)) return;
    (void)gws_note(A.img.crc, n);
    A.hw->notice(text, true);
}

static void look(void) {
    if (!gws_info(&A.img)) return off("");
    const char *why = A.img.version != GWI_MAP_VERSION ? "Image needs other firmware" : A.hw->unfit();
    if (why) return refuse(GWS_TOLD, why);
    A.at = A.sum = 0;
    A.phase = A_SUM;
}

// More of the primary slot into the sum; false: not now. ff_read leaves a host's last job and its result alone
static bool sum_more(void) {
    uint8_t b[PIECE];
    for (unsigned i = 0; i < PIECES && A.at < A.img.len; i++) {
        uint32_t n = A.img.len - A.at < PIECE ? A.img.len - A.at : PIECE;
        if (!ff_read(FF_PRIMARY + A.at, b, n)) return false;
        A.sum = crc32(A.sum, b, n);
        A.at += n;
    }
    return true;
}

static void sum_step(uint32_t now) {
    if (!sum_more()) return settle(now, GWA_RETRY_MS);
    if (A.at < A.img.len) return;
    if (A.sum != A.img.crc) {
        if (gws_noted(A.img.crc, GWS_DARK)) return off(dark_text);
        if (gws_tries(A.img.crc) >= GWS_TRIES) return refuse(GWS_TOLD, "Not installed: System menu");
        A.phase = A_WAIT;
        A.due = now;
    } else if (A.hw->running() == GW_FREEHDS && A.hw->build() == A.img.build) {
        off("");
    } else if (A.power_on) {  // the FPGA had its chance and took golden: never again by itself
        refuse(GWS_NOT_TAKEN, "FPGA didn't take the new image");
    } else {
        off(finish_text);
        A.hw->notice(finish_text, true);
    }
}

static void wait_step(uint32_t now) {
    if ((int32_t)(now - A.due) < 0) return;
    A.due = now + GWA_RETRY_MS;
    const char *why = A.hw->blocked();
    A.text = why ? why : "Waits for a quiet moment";
    if (why || ff_active() || !A.hw->calm()) return;
    if (!gws_try(A.img.crc)) return off("Data flash failed");  // an attempt that can't be counted isn't made
    why = gwi_start(GWI_FREEHDS);
    if (why) return off(why);
    A.phase = A_RUN;
    A.text = "";
    A.due = now;
}

static void run_step(uint32_t now) {
    struct gwi_status st;
    gwi_status(&st);
    if (st.state == GWI_BUSY) {
        char text[] = "FPGA update 00 %: leave it on";
        if ((int32_t)(now - A.due) < 0) return;
        A.due = now + GWA_NOTICE_MS;
        int percent = st.permille / 10 > 99 ? 99 : st.permille / 10;
        text[12] = (char)('0' + percent / 10);
        text[13] = (char)('0' + percent % 10);
        A.hw->notice(text, false);
        return;
    }
    if (st.state != GWI_DONE) {
        while (st.lasting && gws_tries(A.img.crc) < GWS_TRIES && gws_try(A.img.crc)) {
        }
        if (gws_tries(A.img.crc) >= GWS_TRIES) (void)gws_note(A.img.crc, GWS_TOLD);
        off(st.msg);
        A.hw->notice(st.msg, true);
        return;
    }
    A.power_on = false;
    if (A.hw->running() == GW_FREEHDS) {
        A.phase = A_RELOAD;
        A.text = "Loads once nothing is saving";
        A.due = now;
    } else {
        off(finish_text);
        A.hw->notice(finish_text, true);
    }
}

// After a power-on, whatever the choice is: true while it isn't known yet whether an FPGA answers, or while nothing does
// and the stored image is what it was given. Then stock's goes back, and stays; the next start says so
static bool watch_step(uint32_t now) {
    if ((int32_t)(now - A.ask) >= 0) {
        bool dark = A.hw->dark();
        A.ask = now + GWA_ASK_MS;
        if (dark != A.dark) A.asks = 0;
        A.dark = dark;
        if (A.asks < GWA_ASKS) A.asks++;
    }
    if (A.asks < GWA_ASKS || (int32_t)(now - A.due) < 0) return true;
    if (!A.dark) {
        if (A.held && gws_info(&A.img) && gws_noted(A.img.crc, GWS_DARK)) refuse(GWS_NOT_TAKEN, dark_text);
        return A.watch = false;
    }
    if (!A.summing) {
        if (!gws_info(&A.img) || A.img.version != GWI_MAP_VERSION) return A.watch = false;
        A.at = A.sum = 0;
        A.summing = true;
    }
    if (!sum_more()) A.due = now + GWA_RETRY_MS;
    if (A.at < A.img.len) return true;
    if (A.sum != A.img.crc) return A.watch = false;
    if (!A.hw->dark()) {  // only now: asked all over again
        A.asks = 0;
        return true;
    }
    if (gwauto_start(GWI_STOCK)) A.due = now + GWA_RETRY_MS;  // battery low: later
    else (void)gws_note(A.img.crc, GWS_DARK);
    return true;
}

void gwauto_poll(uint32_t now) {
    struct gws_info i;
    if (!A.hw) return;
    if (!A.seen) {
        A.seen = true;
        A.ask = now;
        settle(now, GWA_SETTLE_MS);
    }
    load();
    if (gws_active()) {
        A.storing = true;
        return;
    }
    if (A.storing) {
        struct gws_status st;
        A.storing = false;
        gws_status(&st);
        A.summing = false;
        // A newer image: the user wants ours again
        bool ends = st.state == GWS_DONE && A.held && !A.unreadable && gws_info(&i) && i.crc != A.held_crc;
        if (ends) (void)gwauto_hold(false);
        A.look = true;
    }
    if (A.phase == A_RUN) return run_step(now);
    if (gwi_active()) {  // the user's own install, from the menu or over SCPI: its result is shown there
        A.manual = true;
        return;
    }
    if (A.manual) {
        A.manual = A.look = A.power_on = A.watch = false;
        off("");
    }
    if (A.watch && watch_step(now)) return;
    if (A.held) {
        off(A.unreadable ? "Choice unreadable: System menu" : "");
        return;
    }
    if (A.look) {
        A.look = false;
        settle(now, GWA_STORE_MS);
    }
    switch (A.phase) {
    case A_SETTLE:
        if ((int32_t)(now - A.due) >= 0) look();
        return;
    case A_SUM: sum_step(now); return;
    case A_WAIT: wait_step(now); return;
    case A_RELOAD:
        if (A.hw->may_reload() && gateware_ask_reload()) return off("");
        if ((int32_t)(now - A.due) < 0) return;
        A.due = now + GWA_NOTICE_MS;
        A.hw->notice("FPGA ready: waits for log/save", false);  // in the FPGA's flash, not running yet
        return;
    default: return;
    }
}
