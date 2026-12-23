// Installs the stored FPGA image by itself (owner, 2026-12-19: "we should install ours automatically as opposed to having a
// user do this"; docs/gateware.md "By itself"). Hardware-free over gwinstall.h, whose refusals and proof all hold here.
// Never against the user's lasting choice (stock put back, or a host writing the FPGA's flash), never the same image
// more than GWS_TRIES times, and never again an image that was installed but didn't come up after a power cycle. And the
// way back: at a power-on with the stored image in place and nothing answering (a dark screen), stock's is put back.
#ifndef GWAUTO_H
#define GWAUTO_H

#include <stdbool.h>
#include <stdint.h>

#include "gateware_scpi.h"
#include "gwinstall.h"

#define GWA_SETTLE_MS 10000U  // after the start
#define GWA_STORE_MS 3000U    // after a transfer: the host's last questions first
#define GWA_RETRY_MS 2000U    // between looks at a refusal that can pass
#define GWA_NOTICE_MS 1000U   // between two notices: under a toast's 1.5 s, so it stays up the whole time (owner)
#define GWA_ASK_MS 500U       // does anything answer on the FPGA's bus? Asked from the start on
#define GWA_ASKS 10U          // the same answer in a row is believed, not before GWA_SETTLE_MS

struct gwa_hw {
    const char *(*unfit)(void);    // why never on this unit (its model), NULL if it may
    const char *(*blocked)(void);  // why not now (gwinstall.h), NULL if it may
    bool (*calm)(void);            // nothing else is at work that an install would disturb, or that would disturb it
    bool (*may_reload)(void);      // and nothing would be lost if the scope started over now
    enum gw_running (*running)(void);
    bool (*dark)(void);            // nothing on the bus at all: neither stock's nor any image of ours
    uint32_t (*build)(void);       // of our gateware, when it runs
    void (*notice)(const char *text, bool last);  // one line; LAST: kept on the screen until a key is pressed
};

void gwauto_init(const struct gwa_hw *hw, bool power_on);  // POWER_ON: the FPGA loaded its image at this start
void gwauto_poll(uint32_t now);                            // every main-loop pass, after gwi_poll

bool gwauto_held(void);          // the lasting choice (gws_choice), or it can't be read: no automatic install
bool gwauto_hold(bool held);     // written at once; false: until power-off only. Off: looks at the image anew
const char *gwauto_start(enum gwi_target t);  // the user's own install, as gwi_start: stock's image holds, ours ends the hold
bool gwauto_running(void);       // the install under way is the automatic one
const char *gwauto_text(void);   // what it waits for or ended with, "" if there is nothing to say

#endif
