// Append-only log of versioned, CRC-checked records across flash units (docs/internals.md "Settings storage").
// Hardware-free: flash goes through the ops below (flash.c and dataflash.c on the scope, fakes in the tests).
// Record: magic, sequence, version, length, payload padded to 4 bytes, CRC-32 of all before it. The valid record
// with the highest sequence wins. Two units (the internal pages): a full or damaged unit sends the new record to the
// other (erased first if needed), then the old one is erased. More units (the data flash's ring): records are
// appended to the unit of the newest one; when it is full the next unit is erased if needed and used, and the one
// after is erased ahead of need. A power cut at any point leaves the previous record readable.
#ifndef SETTINGS_LOG_H
#define SETTINGS_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SLOG_MAGIC 0x5453534FU  // "OSST"
#define SLOG_HEADER 12U         // magic, sequence, version, length
#define SLOG_MAX 256U           // payload bytes at most (128 until 2026-12-04: older builds skip a longer record)
#define SLOG_UNITS_MAX 16U

struct slog_flash {
    const uint8_t *mem;  // all units as the CPU reads them, unit 0 first (when READ is NULL)
    uint32_t addr;       // flash address of unit 0, passed to erase, program and read
    uint32_t page;       // bytes per unit
    bool (*erase)(uint32_t addr);                              // one unit, verified, waits
    bool (*program)(uint32_t addr, const void *data, size_t n);  // onto erased flash, verified, waits
    // Optional, after the two above (a literal that stops at `program` is the two-unit log in memory-mapped flash):
    void (*read)(uint32_t addr, void *buf, size_t n);  // NULL: copy from MEM
    uint32_t units;                                    // 0: two
    bool (*erase_start)(uint32_t addr);                // starts the erase of one unit and returns; NULL: none
    bool (*busy)(void);                                // true while an erase or program runs; NULL: never
};

// The newest valid record's payload into OUT if it has VERSION and LEN; false otherwise (none, or another
// version or size: the caller's defaults apply)
bool slog_read(const struct slog_flash *f, uint16_t version, void *out, uint16_t len);
// As slog_read, whatever the record's length: its first CAP bytes (at most) go to OUT and its stored length to *LEN, so
// a build reads the fields of a shorter record (older build) or a longer one (newer build) that it knows
bool slog_read_any(const struct slog_flash *f, uint16_t version, void *out, uint16_t cap, uint16_t *len);
// The newest valid record whatever its version (for copying it to another log): version, length (at most CAP bytes)
bool slog_read_newest(const struct slog_flash *f, uint16_t *version, void *out, uint16_t cap, uint16_t *len);

// A payload is a run of blocks (the first is the core, the rest added by later builds, each only ever appended). A block
// is [previous end, end) of the struct and may have a check of its own.
struct slog_block {
    uint16_t end;
    bool (*valid)(const void *block);  // the block as copied into the struct; NULL: always fine
};
// Fills DST (TOTAL bytes) from DEFAULTS, then replaces each block that lies whole inside the stored LEN bytes of REC
// by the stored one, if its check passes (a failing block keeps its defaults alone). A block past LEN keeps its
// defaults, and bytes of REC past TOTAL are ignored. Returns the blocks taken from REC, or -1 if the first (core)
// block is missing or fails: the caller then uses the defaults for everything.
int slog_merge(void *dst, const void *defaults, uint16_t total, const struct slog_block *blocks, int n, const void *rec,
               uint16_t len);

// The length of the newest valid record if it has VERSION, else 0: which of several record layouts is stored
uint16_t slog_newest_len(const struct slog_flash *f, uint16_t version);

// Appends a record; false if nothing could be written (the previous record still stands). Waits for the flash.
bool slog_write(const struct slog_flash *f, uint16_t version, const void *data, uint16_t len);
// True when the next write of LEN bytes will erase a unit (up to 800 ms on either flash)
bool slog_write_erases(const struct slog_flash *f, uint16_t len);

enum slog_result { SLOG_OK, SLOG_BUSY, SLOG_FAILED };
// As slog_write but never waits for an erase: SLOG_BUSY means an erase or program is running (or was just started)
// and the call is to be repeated later. Only logs with erase_start and busy can answer it; others never do.
enum slog_result slog_try_write(const struct slog_flash *f, uint16_t version, const void *data, uint16_t len);

#endif
