// Waveform records in the SPI data flash (DF_WAVE_*): with a screenshot Save while the scope is stopped, the whole record
// of each channel shown, read back as WAVnnnn.CSV beside SHOTnnnn.PNG on the USB drive. Hardware-free over dataflash.h
// and a record reader (tests/test_waves.c on the fake chip); docs/internals.md "Waveform records".
//
// A ring of 21 slots of 5 sectors as the screenshots' (shots.h): data first, the header last, the slot after the newest
// erased ahead, polled. A record belongs to the shot with its number and time (struct wave_meta seq and ms).
#ifndef WAVES_H
#define WAVES_H

#include <stdbool.h>
#include <stdint.h>

#define WAVE_LEN_MAX 8000U  // deepread.h DEEP_LEN

struct wave_meta {
    uint32_t seq, ms;  // the shot's (shots_request_id)
    uint8_t chmask;    // bit 0 CH1, bit 1 CH2
    uint32_t len;      // samples a channel
    float rate;        // samples a second
    float trig;        // the trigger's sample (time 0)
    float vdiv[2];     // volts a division at the probe tip, at the record's range
    int16_t pos[2];    // counts (25 a division) the trace rides above the centre
    uint32_t when;     // local seconds at the Save (clock.h); 0: no time was set
};

// READ fills DST with N counts of channel CH (1 or 2) of the stopped record, returning N or -1 (deepread.h); BUF
// (WAVE_LEN_MAX bytes) is the record buffer, used from waves_request until the record is stored (waves_busy)
void waves_init(int (*read)(int ch, int8_t *dst, unsigned n), int8_t *buf);
bool waves_request(const struct wave_meta *m);  // false: no chip, one is going, or nothing to store
// Every main-loop pass. MAY_READ: the record buffer is free and the stopped record is still the one asked for;
// the record is read only then. CANCEL: drop a requested record (the scope ran, or the shot failed).
void waves_poll(bool may_read, bool cancel);
bool waves_busy(void);    // a record is asked for or being stored: the record buffer is held
bool waves_active(void);  // any flash work: settings writes wait
bool waves_waiting(void);  // asked for, not read yet

// The record stored for shot (SEQ, MS); false if there is none
bool waves_find(uint32_t seq, uint32_t ms, struct wave_meta *m, unsigned *slot);
// Counts of the record M in SLOT (as waves_find gave them): channel index C (0 the first stored) from sample OFF; false
// if the slot holds another record by now
bool waves_read(unsigned slot, const struct wave_meta *m, unsigned c, uint32_t off, int8_t *dst, uint32_t n);
uint32_t waves_signature(void);  // changes with every record stored or recycled

#endif
