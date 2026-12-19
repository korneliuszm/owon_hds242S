// CRC-32 as zlib's crc32() (reflected 0xEDB88320), which tools/mkinstall.py and the update tool use.
// Hardware-free: tests/test_crc32.c checks it against known values.
#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

uint32_t crc32(uint32_t crc, const void *data, size_t n);  // crc32(0, ...) for a fresh one; chains like zlib's

#endif
