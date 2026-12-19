// The text of :DEBug:DFLASH? (docs/scpi.md): the data flash's identity, state, timings and the newest settings record
// of the ring, as comma-separated key=value pairs.
#ifndef DFLASH_REPORT_H
#define DFLASH_REPORT_H

#include <stddef.h>
#include <stdint.h>

#include "settings_log.h"

#define REPORT_MIN 512U  // BUF: the text (at most about 330 bytes); a record (up to SLOG_MAX) is read into it first

// STORE: where settings come from now (no commas in it). Returns the length.
size_t dflash_report(char *buf, size_t cap, const char *store, uint32_t sck_hz);

#endif
