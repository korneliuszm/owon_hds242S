// Which of the two boards this is, and what differs between them (docs/models.md "The 1 MB boards"). The one place that
// decides, for the loader and the main image: by our own stage 0, which sits where that board's bootloader jumps.
#ifndef BOARDMAP_H
#define BOARDMAP_H

#include <stdbool.h>
#include <stdint.h>

#include "layout.h"

struct boardmap {
    uint32_t stage0_base;     // our stage 0
    uint32_t stage0_version;  // its least version under which loader slots may be written
    uint32_t app_base;        // where the loader puts the main image and starts it
    uint32_t app_max;         // its most bytes: up to loader slot A
    uint32_t rec;             // Owon's unit record
    uint32_t calbin;          // CAL.BIN's 12 KB: Owon's pages at the end of flash
    uint8_t panel_port;       // the panel driver's register under stock's FPGA image (ours: FPGA_PANEL on both)
    bool is_1m;
};

// The board of MEM, the flash from OURS_BASE as the CPU sees it: 1 MB with a stage 0 tag in the page at STAGE0_BASE_1M
// and none at STAGE0_BASE_512K (Owon's bootloader there). Else 512 KB, where the first of them is the main image's first
// page (the build checks that it has no such tag), and the second keeps a stray stage0-1mb.bin from being believed
const struct boardmap *boardmap_of(const uint8_t *mem);
// The version in the tag of board B's stage 0 page; 1 for a page without one (the first build)
uint32_t boardmap_stage0_version(const uint8_t *mem, const struct boardmap *b);

// Decided once, by startup.c before main(); host tests that don't call it get the 512 KB board
void boardmap_init(const uint8_t *mem);
extern const struct boardmap *boardmap_now;
static inline const struct boardmap *boardmap(void) { return boardmap_now; }

#endif
