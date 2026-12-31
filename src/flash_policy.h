// Which flash ranges each image may write (docs/loader-and-updates.md). Hardware-free so tests can walk every
// boundary; flash.c applies it, and nothing else decides. Never allowed: Owon's bootloader, stage 0, the per-unit pages.
// On the 1 MB board stage 0 has the page where the main image starts on the others, so the loader's range takes the board.
#ifndef FLASH_POLICY_H
#define FLASH_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boardmap.h"

// The loader: the main image's pages and the commit page; never a loader slot, so it can't rewrite itself
bool flash_policy_loader(const struct boardmap *board, uint32_t addr, size_t n);
// The main image: the one loader slot named by SLOT (0 A, 1 B; -1 none: nothing), the same place on both boards
bool flash_policy_app(uint32_t addr, size_t n, int slot);

#endif
