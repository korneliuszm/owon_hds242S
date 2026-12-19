// Screenshots kept in the SPI data flash: the Save key stores the composed screen (MCU layer and the FPGA's grid and traces,
// read back as DISP:DATA? does) as a PNG in one of 21 slots of 10 sectors from DF_SHOT_BASE, the 21st always being the one
// recycled, so the newest 20 stay readable. Hardware-free over dataflash.h and scrpng.h (tests/test_shots.c on the fake chip and
// a fake read-back); docs/internals.md "Screenshots".
//
// A slot: page 0 is the header (SHOT_HEADER_LEN bytes, programmed last, so a slot cut short has none and is invalid), the PNG
// follows from +0x100, written as it is made, a piece (6 rows) at a time. The save holds the screen (shots_busy(): no redraw, no
// command taken) while the read-back runs, and goes on in small steps from the main loop; the next slot's erase is done ahead
// of need, polled, with the screen free.
#ifndef SHOTS_H
#define SHOTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scrpng.h"

#define SHOT_KEEP 20U                // shots readable (the 21st slot is the one erased ahead)
#define SHOT_HEADER_LEN 80U
#define SHOT_NAME_LEN 8U

struct shot_info {
    uint32_t seq;  // 1, 2, ... (0 never)
    uint32_t ms;   // uptime at the key press
    char screen[SHOT_NAME_LEN + 1];
    uint32_t bytes;  // the PNG's length
    uint32_t when;   // local seconds at the key press (clock.h); 0: no time was set
};

// After df_open: HW reads the screen back, BUF is the record buffer (SCRPNG_BUF_USED bytes of it are used during a save, which
// then must be free), the palette is RGB565 of regs C0-CC (PAL13) and CD. Reads the 21 headers and starts erasing ahead
// (a blank check, usually). Without a ready data flash everything below refuses.
void shots_init(const struct scrpng_hw *hw, uint8_t *buf, const uint16_t *pal13, uint16_t (*pal_cd)(void));  // CD at each shot

// The Save key (the record buffer must be free). False when nothing was started (a message is queued: busy, no chip). From
// then until shots_busy() is false nothing may be drawn and no command taken: the read-back and the buffer are in use.
bool shots_request(const char *screen, uint32_t now_ms);
bool shots_busy(void);    // a save holds the screen: no redraw, no command
void shots_request_id(uint32_t *seq, uint32_t *ms);  // the last request's number and time (shot_info's)
bool shots_has(uint32_t seq);  // a readable shot has this number
bool shots_active(void);  // any flash work (save, erase ahead, clear): settings writes wait
void shots_poll(uint32_t now_ms);  // every main-loop pass: one small step
void shots_abort(void);   // power-off: a save in progress is dropped (its slot stays invalid)

// The toast to show for a finished save ("Saved 3/20", "Save failed"): true once per event
bool shots_take_message(char *buf, size_t cap);

unsigned shots_count(void);  // readable shots, at most SHOT_KEEP
uint32_t shots_signature(void);  // changes whenever the list of readable shots (their numbers) does: the USB drive's media change
bool shots_info(unsigned n, struct shot_info *i);  // n = 1 is the oldest, shots_count() the newest
bool shots_verify(unsigned n);  // the file's CRC-32 against the header: reads up to 40 KB, about 11 ms
// A reader of shot N: from here until shots_stream_end() its slot is not erased (the save that would recycle it is
// refused, as is a Clear); any other save goes on. A reader idle for 60 s is dropped.
bool shots_stream_begin(unsigned n);
uint32_t shots_stream_len(void);  // the PNG's length (0 without a reader)
// Bytes OFF.. of the stream's PNG. A read waits for an erase running on the chip.
bool shots_read(uint32_t off, void *buf, size_t len);
void shots_stream_end(void);
bool shots_clear(void);  // erases every slot, polled; false while a save or a stream is going

// "state=..,count=..,..." for :SAVe:SHOT:STATus?; returns the length
size_t shots_status(char *buf, size_t cap);
#define SHOTS_STATUS_MIN 256U

#endif
