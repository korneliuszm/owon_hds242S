// The loader's update commands and its UART line receiver, hardware-free (tests/test_update.c): flash goes
// through flash.h, and the loader (or a test's fakes) provides the three functions at the end.
#ifndef UPDATE_H
#define UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "line_rx.h"
#include "scpi.h"

#define UPDATE_DATA_MAX 120U  // bytes per :LOADer:DATA line (240 hex digits fit SCPI_LINE_MAX)
#define UPDATE_PUT_MAX 171U   // bytes per :LOADer:PUT line (228 base64 characters; the line is 254 with its CRC)
#define UPDATE_WINDOW 8192U   // RAM for bytes received but not yet programmed (a multiple of FLASH_PAGE)
#define UPDATE_STALL_MS 30000U  // a job with no update line for this long fails, so the power key works again (C1)

// Registers :LOADer:BEGin, :DATA, :DATA?, :PUT, :PUT?, :WINdow?, :LAYout?, :END?, :RUN and :STATus?; reason: why the
// loader stayed.
void update_register(const char *reason);
bool update_image_ok(const char **why);  // committed, plausible vectors, CRC over the flash matches
bool update_receiving(void);             // between BEGin and END?, or until UPDATE_STALL_MS without a line
void update_poll(uint32_t now_ms);       // every loop pass: ends a stalled job
bool update_run_requested(void);         // :LOADer:RUN accepted
void update_set_dry_run(bool on);        // a rehearsal: every check and count as real, no flash erased or programmed
bool update_dry_run(void);

// For the loader's screen
enum update_state { UPDATE_IDLE, UPDATE_RECEIVING, UPDATE_DONE, UPDATE_FAILED };
struct update_progress {
    enum update_state state;
    uint32_t received, length;  // bytes in order so far, of the announced length
    const char *reason;         // why the loader stayed, or why the last job failed
};
void update_progress(struct update_progress *p);

// Provided by the loader, or by a host test
const uint8_t *update_flash(uint32_t addr);  // flash contents at addr
bool update_vectors_ok(uint32_t base, uint32_t limit);
void update_feed(void);  // the watchdog, around flash erases

#endif
