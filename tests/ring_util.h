// Shared by the data flash ring tests: payloads that name their record, and an independent walk of the raw ring.
#ifndef RING_UTIL_H
#define RING_UTIL_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "crc32.h"
#include "fake_dataflash.h"
#include "settings_log.h"

// A payload of LEN bytes that tells its number N (first four bytes) and fills the rest from it
static inline void mkpay(uint8_t *p, unsigned len, uint32_t n) {
    for (unsigned i = 0; i < len; i++) p[i] = (uint8_t)(n * 31U + i * 17U + 1U);
    if (len >= 4) {
        p[0] = (uint8_t)n, p[1] = (uint8_t)(n >> 8), p[2] = (uint8_t)(n >> 16), p[3] = (uint8_t)(n >> 24);
    }
}

static inline unsigned pay_len(uint32_t n) { static const unsigned l[4] = {48, 112, 120, 128}; return l[n % 4U]; }

// The newest valid record by reading every unit's records straight from the fake's memory (the scan under test reads
// only the two newest units): its number from the payload's first four bytes, or -1
static inline long brute_newest(void) {
    long best = -1;
    uint32_t best_seq = 0;
    for (uint32_t u = 0; u < DF_RING_UNITS; u++) {
        const uint8_t *m = fd_mem + DF_RING_BASE + u * DF_SECTOR;
        for (uint32_t off = 0; off + 16 <= DF_SECTOR;) {
            uint32_t magic = m[off] | m[off + 1] << 8 | (uint32_t)m[off + 2] << 16 | (uint32_t)m[off + 3] << 24;
            uint32_t len = m[off + 10] | m[off + 11] << 8, size = 12 + ((len + 3) & ~3U) + 4;
            if (magic != SLOG_MAGIC || len > SLOG_MAX || off + size > DF_SECTOR) break;
            uint32_t seq = m[off + 4] | m[off + 5] << 8 | (uint32_t)m[off + 6] << 16 | (uint32_t)m[off + 7] << 24;
            uint32_t crc = m[off + size - 4] | m[off + size - 3] << 8 | (uint32_t)m[off + size - 2] << 16 |
                           (uint32_t)m[off + size - 1] << 24;
            if (crc32(0, m + off, size - 4) == crc && (best < 0 || (int32_t)(seq - best_seq) > 0)) {
                best_seq = seq;
                best = (long)(m[off + 12] | m[off + 13] << 8 | (uint32_t)m[off + 14] << 16 | (uint32_t)m[off + 15] << 24);
            }
            off += size;
        }
    }
    return best;
}

#endif
