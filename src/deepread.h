// Deep-memory read: the whole acquisition record of one channel, as stock's CSV export reads it (08023F00).
// Sequence and evidence: docs/re/fpga-registers.md, "Whole record". Not in stock's SCPI.
#ifndef DEEPREAD_H
#define DEEPREAD_H

#include <stdbool.h>
#include <stdint.h>

#define DEEP_LEN 8000U   // values per channel: stock's 8K record (reg 0x1A, table 08046A9C)
#define DEEP_BUF_LEN (DEEP_LEN + 64U)  // 64 more: a streamed reply's unsent rest plus the next channel's whole record (zoyi_scpi.c)
#define DEEP_BLOCK 600U  // reads between watchdog feeds (stock's block, 0803EFCC; its discards are left out)
#define DEEP_TIMEOUT_MS 1000U  // per ready flag (0x4E, 0x3B), as stock's 080237F0

struct deep_info {
    uint32_t reads, timeouts;  // records read, given up
    uint32_t mode_wait_ms, ready_wait_ms;  // last waits for 0x4E and 0x3B
    bool stopped_for_pair;     // the last pair read stopped a running acquisition and restarted it
    void (*waiting)(void), (*ready)(void);  // set by deep_read_at for the backend: while it waits, and at the ready record
    uint32_t start_us, ready_us, done_us;  // deep_set_clock's reading when deep_read began, when 4E was seen, when the reads ended
};

// A microsecond counter for the stamps above (0 reads: none kept), and a function called while a read waits for the FPGA,
// with the microseconds waited so far (the decode log programs its flash then: decode_scpi.c)
void deep_set_clock(uint32_t (*us)(void));
void deep_set_idle(void (*idle)(uint32_t waited_us));
const struct deep_info *deep_stats(void);

// On: a read of a running acquisition first waits until its record is whole (a record's length after the last restart,
// up to 400 ms; not rolling). The decode log asks for it; the 0.5 s decode cycle never needed it.
void deep_set_fresh(bool on);


// n (<= DEEP_LEN) values of CH1 or CH2, signed counts (25 per division, as the screen readout).
// Returns n, or -1 if a ready flag didn't come; the acquisition setup is restored either way. Also -1, nothing
// touched, while running and no pause is allowed (ours: a capture over the shown record, or a Stop waiting for it).
int deep_read(int ch, int8_t *dst, unsigned n);
// The same from value first: a record longer than DEEP_LEN (our gateware's, to 65536) is read in pieces
int deep_read_at(int ch, int8_t *dst, uint32_t first, unsigned n);
// wav_measure over values first to end of a record of any length, read through deep_buffer(): a longer one in pieces,
// twice, so the caller holds it (stopped, or the lease). False if a read failed.
struct wav_meas;
bool deep_measure(int ch, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m);
// A save's values: at most n, every stride-th from first, so that they cover the screen of a longer record, about its
// centre. A peak record keeps its (max, min) pairs: each is of 2 x stride values.
struct deep_cut {
    uint32_t first, stride, n;
    bool peak;
};
void deep_cut_shown(struct deep_cut *c, unsigned n);
int deep_read_cut(int ch, int8_t *dst, const struct deep_cut *c);  // dst has DEEP_BUF_LEN bytes; c->n, or -1

// Before reading both channels of one record: pauses a running acquisition (true if it did; false when stopped or
// already paused), so both reads see the same record. deep_resume(true) restarts it.
bool deep_hold(void);
void deep_resume(bool was_running);

// The one record buffer (DEEP_LEN bytes), all in main context: deep reads and decodes (scope screen, not while
// usb_tx_busy()), any one USB reply sent from it, and the meter's trend at its end while the meter screen is up.
int8_t *deep_buffer(void);
#define DEEP_REPLY_CAP 4096U  // replies allowed off the scope screen stay below this: the trend sits above

#endif
