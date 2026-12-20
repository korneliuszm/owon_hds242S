// The decode log: what a serial decoder read (Modbus RTU first), kept in the SPI data flash (DF_DLOG_*) for later analysis
// and reverse engineering, and read out over SCPI (:DECode:LOG, docs/scpi.md). Hardware-free over dataflash.h
// (tests/test_dlog.c on the fake chip); docs/internals.md "Decode log".
//
// A ring of 4 KB sectors written in order and shared by up to DLOG_LOGS logs, as the meter logs (mlog.h). Each sector starts
// with a 32-byte tag (magic "OSDL", the log's session, the sector's index in the log, the log's start in local seconds, the
// protocol and UART format, a CRC-32 at 28), then records of 6 to 254 bytes written one after the other and never across a
// sector's end (the rest of the sector stays blank, FF):
//     length (1, the whole record, never FF), type (1), body, check (2: the low 16 bits of the CRC-32 of the bytes before it)
// A torn record (a power cut mid-program) fails its check and ends the sector. Times are microseconds since the log's start,
// 6 bytes, little endian. Types:
//     FRAME  flags (1), t (6), duration (3, us), baud (3), data (0-237 bytes): one Modbus RTU or UART frame
//     GAP    flags (1), t (6) of the first dead window, windows (2), dead us (4, their sum), longest dead us (4), bytes
//            lost at the edges of records (2), records dropped for lack of RAM (2): between two captures the FPGA is read out
//            and not recording; the windows since the last frame are written once, before the next
//     ITEM   protocol (1), t (6), duration (3), value (4), flags (2): one item of any other decoder (decode.h)
//     END    reason (1, enum dlog_end), t (6)
// Frames are exactly what the decoder shows: a Modbus frame is its bytes address, function, data and the CRC as sent.
#ifndef DLOG_H
#define DLOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dflash_layout.h"

#define DLOG_LOGS 8U
#define DLOG_SECTOR_BYTES 4096U
#define DLOG_VIEWS (DLOG_LOGS + 1U)  // the stored logs and the one running (which evicts the oldest as it grows)
#define DLOG_TAG_LEN 32U
#define DLOG_DATA_LEN (DF_SECTOR - DLOG_TAG_LEN)  // 4064 bytes of records a sector
#define DLOG_REC_MAX 254U
#define DLOG_FRAME_HEAD 17U
#define DLOG_FRAME_MAX (DLOG_REC_MAX - DLOG_FRAME_HEAD)  // 237 data bytes
#define DLOG_SECTORS_MAX (DF_DLOG_SECTORS - 1U)          // a log ends when it would meet its own start

enum dlog_type { DLOG_FRAME = 1, DLOG_GAP, DLOG_ITEM, DLOG_END };

// FRAME flags
enum {
    DLOG_F_CRCBAD = 1U << 0,   // Modbus: the CRC is wrong
    DLOG_F_CUT = 1U << 1,      // cut by the end of the record (no CRC; bytes may follow in the next capture, after a dead window)
    DLOG_F_FRAMING = 1U << 2,  // a stop bit low in it
    DLOG_F_PARITY = 1U << 3,   // a parity error in it (UART; for Modbus the CRC says)
    DLOG_F_GAP15 = 1U << 4,    // Modbus: silence of more than 1.5 characters inside the frame
    DLOG_F_SHORT = 1U << 5,    // Modbus: under four bytes, no frame
    DLOG_F_TRUNC = 1U << 6,    // longer than DLOG_FRAME_MAX: the rest is not kept
};

// GAP flags
enum { DLOG_G_DROPPED = 1U << 0 };  // records were lost because the RAM queue was full

enum dlog_end { DLOG_END_NONE, DLOG_END_STOPPED, DLOG_END_FULL, DLOG_END_FAILED };

// Time: SETCLOCK gives a free-running microsecond counter (df_now_us: 32 bits, wraps in 71 minutes, so something must
// ask at least that often: every poll does). dlog_time() turns one of its readings into microseconds since the running log's
// start; it is meant for stamps no older than a few minutes.
void dlog_set_clock(uint32_t (*us)(void));
uint64_t dlog_time(uint32_t stamp);

void dlog_init(void);  // after df_open: finds the stored logs (reads every sector's tag); no ready chip: never starts
// A new log after the newest, from the first poll it is ready; PROTO and FMT (bits - 5 | parity << 2 | (stop - 1) << 4) go in
// every sector's tag; its start time from clock.h (none while it has none)
bool dlog_start(uint8_t proto, uint8_t fmt, uint32_t now_ms);
void dlog_stop(void);  // writes what waits (waiting for an erase, if need be), then the end
bool dlog_running(void);
enum dlog_end dlog_last_end(void);
// Every main-loop pass, and while waiting for the FPGA: programs what waits in the RAM queue once enough has gathered (or
// 250 ms have passed), else one small step of the erase of the sector ahead. Never waits for an erase.
void dlog_poll(uint32_t now_ms);
bool dlog_active(void);  // a sector is being checked or erased: settings writes wait

// What goes into the log. Each returns false (and counts it) if the RAM queue is full. T is dlog_time()'s.
bool dlog_frame(uint64_t t, unsigned flags, uint32_t dur_us, uint32_t baud, const uint8_t *data, unsigned n);
bool dlog_item(uint64_t t, unsigned proto, uint32_t dur_us, uint32_t value, unsigned flags);
// A capture's end: the FPGA is not recording from T for DEAD_US (reported as it is measured, when the next capture's
// start is known); LOST bytes were read at the record's edges but are in no frame.
void dlog_dead(uint64_t t, uint32_t dead_us, unsigned lost);

struct dlog_stats {
    uint32_t frames, items, bytes;  // put in the queue (bytes: frame data)
    uint32_t windows, dead_us;      // dead windows, their sum
    uint32_t dropped;               // records lost for lack of queue
    uint32_t sectors;               // of the running log, tag written
    uint32_t captures;
};
void dlog_stats(struct dlog_stats *s);
void dlog_count_capture(void);

// Stored logs, oldest first; the running one is the last
struct dlog_view {
    uint32_t session, start;  // start: local seconds, 0: no time was set
    uint32_t sectors, first;  // first: the index of the first sector kept (older ones gave way to newer logs)
    uint8_t proto, fmt;
};
unsigned dlog_list(struct dlog_view v[DLOG_VIEWS]);
uint32_t dlog_signature(void);  // changes when a log starts, ends or goes
// Sector K (counted from the log's start) of log SESSION as stored, DF_SECTOR bytes; false if that sector or log is no
// longer stored. What waits in the queue of the running log is not in it yet (dlog_flush first).
// N bytes from byte OFFSET of a stored log (its sectors in order, as dlog_read_sector gives them); false: no such log or past its end
bool dlog_read_bytes(uint32_t session, uint32_t off, uint8_t *dst, uint32_t n);
bool dlog_read_sector(uint32_t session, uint32_t k, uint8_t *dst);
void dlog_flush(void);  // writes what waits in the queue, waiting for an erase if need be (the running log only)

// One record of a sector's data (the bytes after the tag): OFF is where it starts and is moved past it; false at the end
// (blank, or a record that fails its check)
struct dlog_rec {
    uint8_t type, flags;
    uint64_t t;
    uint32_t dur, baud, value, dead, dead_max;
    uint16_t windows, lost, dropped, itflags;
    const uint8_t *data;
    uint8_t n;
};
bool dlog_next(const uint8_t *data, uint32_t *off, struct dlog_rec *r);

#endif
