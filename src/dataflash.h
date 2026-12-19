// Driver for the SPI0 data flash (GD25Q64E), hardware-free over a tiny bus (spi_hw.c on the scope, a fake chip in
// tests/fake_dataflash.h). Commands: 9F, 05, 35 (status), 03 (read), 06 + 02 (page program), 06 + 20 (4 KB sector
// erase); nothing else is ever sent. Busy is polled from the status register, never waited out by a fixed delay.
// What may be written is decided in dataflash_policy.c. One chip: the state is static. docs/internals.md "Settings storage".
#ifndef DATAFLASH_H
#define DATAFLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dflash_layout.h"
#include "settings_log.h"

struct df_bus {
    void (*select)(bool on);  // chip select: true = low
    uint8_t (*xfer)(uint8_t out);
    void (*feed)(void);       // watchdog, called in every wait
    uint32_t (*us)(void);     // free-running microseconds
};

enum df_state {
    DF_CLOSED,     // df_open not run
    DF_ABSENT,     // JEDEC reads all 00 or all FF
    DF_WRONG_ID,   // another chip: nothing is written
    DF_NOT_OURS,   // our region holds something that is not our superblock and ring: nothing is written
    DF_READ_ONLY,  // a program or erase did not take (block protect, write protect): nothing more is written
    DF_FAULT,      // stuck busy
    DF_READY,
};

struct df_info {
    enum df_state state;
    uint8_t jedec[3];
    uint8_t sr1, sr2;  // as last read (df_open, df_status)
    uint32_t last_prog_us, max_prog_us;    // one page program, CS high to WIP clear
    uint32_t last_erase_us, max_erase_us;  // one sector erase, start to the poll that saw it done
    uint32_t progs, erases, errors, refused;
};

void df_init(const struct df_bus *bus);  // binds the bus and forgets everything
// Reads the JEDEC ID (DF_JEDEC_GD or DF_JEDEC_MX), the status registers and the superblock; creates the superblock if the
// region is blank. Writes nothing in any other case.
enum df_state df_open(void);
const struct df_info *df_info(void);
void df_status(void);  // reads the status registers into the info (allowed while an erase runs)
const char *df_state_name(enum df_state s);

void df_read(uint32_t addr, void *buf, size_t n);              // waits for a running erase first
bool df_program(uint32_t addr, const void *data, size_t n);    // split at 256-byte pages, waits, compared
bool df_erase(uint32_t addr);                                  // one sector, waits, compared with FF
bool df_erase_start(uint32_t addr);                            // starts a sector erase and returns
uint32_t df_now_us(void);                                      // the bus's free-running microseconds
bool df_busy(void);                                            // an erase started by df_erase_start is still running

// The settings ring as a settings_log.c log: 16 sectors from DF_RING_BASE
const struct slog_flash *df_ring(void);

#endif
