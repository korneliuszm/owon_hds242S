// Which data-flash addresses the main image may write (docs/internals.md "Settings storage"): the superblock sector, the settings
// ring, the one test sector of :DEBug:DFLASH:ETEST, the 21 screenshot slots (0x712000-0x7E3FFF) and the reference
// waveforms' 8 sectors (0x7E4000-0x7EBFFF), the FPGA image to install (0x100000-0x1C4FFF), the meter logs (0x200000-0x606FFF), the decode log (0x607000-0x696FFF) and the waveform records (0x697000-0x6FFFFF),
// nothing else. The rest, stock's volume's used part below 0x100000 included, is never written, and
// there is no chip or block erase in the code. Hardware-free so tests can walk every sector; dataflash.c applies it.
#ifndef DATAFLASH_POLICY_H
#define DATAFLASH_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool dataflash_policy_write(uint32_t addr, size_t n);  // a program of N bytes at ADDR (N > 0)
bool dataflash_policy_erase(uint32_t addr);            // a 4 KB sector erase starting at ADDR

#endif
