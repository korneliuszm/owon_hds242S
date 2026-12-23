// The FPGA's configuration flash (GD25Q16, SPI1), written by the main image for our gateware (docs/gateware.md "Gateware
// store"). Hardware-free over dataflash.h's bus (spi1_hw.c on the scope, tests/fake_fpgaflash.h). Two slots: the FPGA
// loads the primary one and, if that fails, the golden one. Golden is only ever a copy of the primary, made once; what
// a host sends goes to the primary alone, and only while golden matches the CRC the host knows and starts as an image does.
// A slot's first sector is erased first and programmed last, its start (with the sync word) as the very last command, so a
// write cut short leaves no valid primary.
#ifndef FPGAFLASH_H
#define FPGAFLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dataflash.h"

#define FF_SIZE 0x200000U
#define FF_SECTOR 0x1000U
#define FF_PAGE 0x100U
#define FF_SLOT 0xC0000U       // an image is at most this long
#define FF_PRIMARY 0x000000U
#define FF_GOLDEN 0x0D0000U
#define FF_JEDEC 0xC84015U
#define FF_PUT_MAX 192U        // bytes in one ff_put
#define FF_HEAD 0x80U          // an image's start: the last ff_put, whole

enum ff_state {
    FF_IDLE,       // nothing done yet
    FF_BUSY,       // a job runs: ff_poll
    FF_RECEIVING,  // erased, waits for ff_put
    FF_DONE,
    FF_FAILED,     // ff_status().why
};
enum ff_job { FF_NONE, FF_CRC, FF_KEEP, FF_RESTORE, FF_WRITE };

struct ff_status {
    enum ff_state state;
    enum ff_job job;
    const char *why;
    uint32_t done, total;  // progress, in bytes
    uint32_t crc;          // of the last range summed
    uint32_t next;         // the offset ff_put takes next
};

// hold(true) takes the SPI pins, hold(false) leaves them to the FPGA: called around every job and read
void ff_init(const struct df_bus *bus, void (*hold)(bool on));
bool ff_start_ok(const uint8_t *d, size_t n);  // d, an image's first 0x10C bytes or more: FF padding, sync word, IDCODE
#define FF_START_LEN 0x10CU
uint32_t ff_jedec(void);       // the chip's ID, FF_JEDEC or nothing is ever written
void ff_status(struct ff_status *st);
bool ff_active(void);          // a job runs or an image is half received
void ff_leave(void);           // ends the job where it is, as a power cut would, and leaves the pins to the FPGA
bool ff_read(uint32_t addr, void *buf, size_t n);  // not while a job runs

// Jobs: false when refused (one is running, a bad range, not our chip, or it is still busy). Then ff_poll every main-loop pass
bool ff_crc(uint32_t addr, uint32_t len);
bool ff_keep(uint32_t crc);     // primary to golden, if the primary slot has this CRC and golden is empty or a part of it
bool ff_restore(uint32_t crc);  // golden to primary, if golden has this CRC
bool ff_prove(uint32_t crc);    // the same, but every sector is erased and written even where both are equal already
bool ff_begin(uint32_t len, uint32_t crc, uint32_t golden_crc);  // checks golden, erases the primary slot
// The image from 0x1000 up, then 0x80 to 0x1000, then its first 0x80 bytes in one piece (ff_status().next; the image's length
// once all is in). False: refused, or the flash failed
bool ff_put(uint32_t off, const uint8_t *d, size_t n);
bool ff_end(void);              // sums the image; a wrong CRC erases the first sector again
void ff_poll(void);

// The one rule for writes, walked by tests/test_fpgaflash.c: which sectors a job may erase or program
bool ff_may_write(enum ff_job job, uint32_t addr, uint32_t len);

#endif
