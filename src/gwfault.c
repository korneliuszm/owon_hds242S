#include "gwfault.h"

#include "hot.h"
#include "log.h"

static const struct gwfault_ops *ops;
static struct {
    enum gwfault_phase phase;
    unsigned bad, tries;     // bad readings, recoveries, in a row
    uint32_t polled, since;  // the last reading; when the fault was seen, or the last recovery
    uint32_t recovered;
    bool shown;
    const char *why;
} g;

// Both end with the way back, which is the user's: the firmware can't know that the golden copy is stock's and good
static const char text_again[] = "The FPGA keeps losing its setup.\nOutputs are off. Switch off and on.\nIf it returns, "
                                 "load stock's:\ngateware.py reload golden";
static const char text_gone[] = "The FPGA stopped or runs another\ngateware: its outputs can't be set.\n"
                                "Disconnect Gen Out, then switch\noff and on.";

void gwfault_init(const struct gwfault_ops *o) {
    ops = o;
    g = (__typeof__(g)){.phase = GWFAULT_OK};
}

SLOW static void give_up(const char *why) {
    g.phase = GWFAULT_FAILED;
    g.why = why;
    g.shown = false;
    log_printf("gateware fault: given up after %u recoveries in a row", g.tries);
}

SLOW static void seen(uint32_t now, enum scope_fpga_state s) {
    log_printf("gateware fault: %s", s == SCOPE_FPGA_RESET  ? "registers lost (the PLL's lock, or a reset)"
                                     : s == SCOPE_FPGA_WAIT ? "no answer"
                                                            : "another gateware answers");
    ops->down();
    if (g.recovered && now - g.since >= GWFAULT_CALM_MS) g.tries = 0;
    g.since = now;
    g.phase = GWFAULT_DOWN;
    if (g.tries >= GWFAULT_TRIES) give_up(text_again);
}

SLOW static void wait_up(uint32_t now, enum scope_fpga_state s) {
    if (s == SCOPE_FPGA_RESET) {
        ops->restore();
        g.tries++;
        g.recovered++;
        g.bad = 0;
        g.since = now;
        g.phase = GWFAULT_OK;
        log_printf("gateware fault: set up again (%u in a row, %lu since power-on)", g.tries,
                   (unsigned long)g.recovered);
    } else if (now - g.since >= GWFAULT_WAIT_MS) {
        give_up(text_gone);
    }
}

void gwfault_poll(uint32_t now) {
    if (!ops || now - g.polled < GWFAULT_POLL_MS) return;
    g.polled = now;
    enum scope_fpga_state s = ops->state();
    if (g.phase == GWFAULT_OK) {
        if (s == SCOPE_FPGA_OK) g.bad = 0;
        else if (++g.bad >= 2U) seen(now, s);  // twice: a single bad reading writes nothing
    } else if (g.phase == GWFAULT_DOWN) {
        wait_up(now, s);
    } else if (!g.shown && s != SCOPE_FPGA_WAIT) {  // the message needs an FPGA that answers
        g.shown = true;
        ops->show(g.why);
    }
}

void gwfault_info(struct gwfault_info *i) {
    i->phase = g.phase;
    i->recovered = g.recovered;
}
