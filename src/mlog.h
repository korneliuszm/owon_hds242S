// The meter logs in the SPI data flash (DF_MLOG_*): readings at a fixed interval while a log runs, read back as
// METERnnn.CSV on the USB drive. Hardware-free over dataflash.h (tests/test_mlog.c on the fake chip); docs/internals.md
// "Meter log and waveform records".
//
// Up to 20 logs share one ring of sectors, written in order. A sector holds a 28-byte tag (the log's session, the
// sector's index in it, the interval, its start in local time, a check) and 339 rows of 12 bytes (the value, tenths of a second since the start
// with the function, and a check over both and the session programmed last). A new log starts after the newest; the
// sector ahead is erased before use, polled, never waited for, and takes the oldest log's first sector when the ring is
// full (that log loses its start, or goes). With 20 logs kept a new one drops the oldest at its first row. After a power
// cut a log ends at its last whole row.
#ifndef MLOG_H
#define MLOG_H

#include <stdbool.h>
#include <stdint.h>

#include "dflash_layout.h"
#include "meterfmt.h"

#define MLOG_LOGS 20U
#define MLOG_ROWS_PER_SECTOR 339U
#define MLOG_ROWS_MAX (MLOG_ROWS_PER_SECTOR * (DF_MLOG_SECTORS - 1U))  // 397,986 a log: 4.6 days at 1 s
#define MLOG_INTERVALS 9U  // OpenOSC's log intervals: 1, 2, 5, 10, 30, 60, 120, 300, 600 s
uint32_t mlog_interval_s(unsigned index);  // index MLOG_INTERVALS or more: 1 s
const char *mlog_interval_name(unsigned index);  // "1 s" ... "10 min"

enum mlog_end { MLOG_END_NONE, MLOG_END_STOPPED, MLOG_END_FULL, MLOG_END_FAILED };

struct mlog_sample {
    bool have;  // a reading is shown (else the row holds LOGCSV_NONE)
    bool ol;    // over range (LOGCSV_OL)
    uint8_t func;  // enum meter_func, or METER_LOG_CLAMP_*
    float value;  // base units, the meter's own reading (no relative or hold; in amperes with a clamp)
};

void mlog_init(void);  // after df_open: finds the stored logs (reads every sector's tag); no ready chip: never starts
// A new log after the newest, from the first poll it is ready; its start time from clock.h (none while it has none)
bool mlog_start(unsigned interval, uint32_t now_ms);
void mlog_stop(void);
bool mlog_running(void);  // started (its first sector may still be being erased)
enum mlog_end mlog_last_end(void);
// Every main-loop pass: a row when one is due, else one small step of the erase ahead. S: the reading now.
void mlog_poll(uint32_t now_ms, const struct mlog_sample *s);
bool mlog_active(void);  // a sector is being checked or erased: settings writes wait

// A stored log: its session (from 1, never reused once a log has a row), the interval index it was taken at, and its
// rows: FIRST is the index of the first kept (rows before it gave way to newer logs), ROWS how many follow
struct mlog_view {
    uint32_t session, first, rows;
    uint32_t start;  // local seconds at the start (row 0); 0: no time was set
    unsigned interval;
};
unsigned mlog_list(struct mlog_view v[MLOG_LOGS]);  // oldest first; the count
void mlog_view(struct mlog_view *v);  // the newest (session 0: none)
uint32_t mlog_signature(void);  // changes when a log starts, ends or goes; not with each row or a lost sector
// Row I (counted from the log's start) of log SESSION; false if that row or log is no longer stored
bool mlog_row(uint32_t session, uint32_t i, uint32_t *tenths, enum meter_func *f, float *value);

#endif
