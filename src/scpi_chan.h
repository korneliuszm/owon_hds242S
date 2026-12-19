// The line buffer of one SCPI link over USB (the vendor interface, the CDC serial port) and the rule for running several:
// lines are cut from the packets in the interrupt, run in the main loop one reply at a time, and each reply goes back to the
// link its line came from. Hardware-free (tests/test_scpi_chan.c); usb_comp.c owns the endpoints.
#ifndef SCPI_CHAN_H
#define SCPI_CHAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scpi.h"

struct scpi_chan {
    uint8_t *buf;
    size_t cap;  // buffer size: a full line plus one packet
    unsigned mps;  // OUT packet size: the buffer is full when less than that is left
    volatile size_t len;
    volatile bool ready;  // lines wait to be run: the OUT endpoint stays NAK until they are
    size_t start;         // main context: where the next line begins
    bool discarding;      // dropping the rest of an over-long line
    uint8_t blk;          // an IEEE 488.2 block's bytes are arriving (CHAN_BLK_*), then its line's end
    bool blk_failed;      // its error is queued already
    uint32_t blk_left;    // its bytes still to come
    size_t idle_len;      // chan_idle: len when last polled, and when it last moved
    uint32_t idle_at;
};

// The one command that takes an IEEE 488.2 definite-length block (#<d><len><bytes>) as its argument (SOUR:ARB:DATA).
// Its bytes go to data() as they arrive, never through the line buffer, so a block may be longer than a line; any
// byte, LF included, is data. OWNER is the channel. Errors as OpenOSC's: -161 #0, a malformed length, a byte before the
// LF that ends the line, or CHAN_BLOCK_IDLE_MS without a byte; -168 a block to another command; -108 to the query;
// -104 another argument beside it.
struct chan_block_cmd {
    const char *pattern;                               // its header, as scpi_cmd_t's (no numeric suffix)
    int (*begin)(const void *owner, uint32_t bytes);   // 0 takes the block; else its error, and the bytes are dropped
    void (*data)(const void *owner, const uint8_t *p, size_t n);
    int (*end)(const void *owner);                     // at the LF after it: 0 or the error
    void (*abort)(const void *owner);                  // cut short
};
void chan_block_cmd(const struct chan_block_cmd *cmd);
#define CHAN_BLOCK_IDLE_MS 3000U
#define CHAN_ERR_BLOCK -161          // invalid block data
#define CHAN_ERR_BLOCK_NOT_ALLOWED -168

void chan_init(struct scpi_chan *c, uint8_t *buf, size_t cap, unsigned mps);
void chan_reset(struct scpi_chan *c);  // empties it (bus reset, configuration): the caller then re-arms the endpoint
// Interrupt context, only while !ready: one OUT packet. True: the endpoint may take another packet
bool chan_rx(struct scpi_chan *c, const uint8_t *pkt, size_t n);
// Main context, when ready. Runs lines until one has a reply (true: OUT holds it, more lines may follow) or none is left
// (false: the buffer is emptied and *REARM says the endpoint may be armed again)
bool chan_step(struct scpi_chan *c, scpi_out_t *out, bool *rearm);
// Main context, every poll, with the interrupt held off: a block with no byte for CHAN_BLOCK_IDLE_MS is cut short (-161)
// and the buffer emptied. True when it was
bool chan_idle(struct scpi_chan *c, uint32_t now);

// Runs the channels in turn, none favoured: the index of the one whose reply is in OUT, or -1. REARM(c) for each channel
// found empty. *RR remembers where to start.
int chans_poll(struct scpi_chan *const *c, unsigned n, unsigned *rr, scpi_out_t *out, void (*rearm)(struct scpi_chan *));

#endif
