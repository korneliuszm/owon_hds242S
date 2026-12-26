// Loader slots A and B and the boot choice (docs/loader-and-updates.md). Hardware-free: shared by stage 0, the
// main image's slot writer and the host tests, so all of them judge a slot the same way.
// Flash is read through MEM, the bytes at OURS_BASE up to FLASH_END as the CPU sees them. The slots
// and the commit page lie at the same place on both boards.
#ifndef SLOTS_H
#define SLOTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "layout.h"

#define SLOT_BASE(i) ((i) ? SLOT_B_BASE : SLOT_A_BASE)
#define SLOTS_MEM ((const uint8_t *)(uintptr_t)OURS_BASE)  // the real flash as MEM
#define SLOT_NAME(i) ((i) < 0 ? '-' : (i) ? 'B' : 'A')

struct slot_info {
    bool valid;  // header, vectors, tag and CRC-32 all check out
    uint32_t version, length, crc;
};

struct slots {
    struct slot_info slot[2];
    int active;  // the slot stage 0 jumps to: the higher version, A on a tie; -1 when neither is valid
};

enum boot_target { BOOT_SLOT_A, BOOT_SLOT_B, BOOT_APP, BOOT_NONE };

// Stack pointer in RAM, Thumb reset vector inside [base, base + length)
bool slots_vectors_ok(const uint8_t *img, uint32_t base, uint32_t length);
// A loader image for slot SLOT (length, vectors, tag): its version in *VERSION
bool slots_image_ok(const uint8_t *img, uint32_t length, int slot, uint32_t *version);
// The header page's 20 bytes for an image already written: magic, version, length, CRC-32, check
void slots_make_header(struct slot_header *h, uint32_t version, uint32_t length, uint32_t crc);

void slots_scan(const uint8_t *mem, struct slots *out);
// The slot to start: the active one, or with OTHER (a held rollback key) the other if it is valid too; -1 none
int slots_pick(const struct slots *s, bool other);
// Main image committed (COMMIT_PAGE) and intact, on the board stage 0 is built for (stage0/stage0_board.h): stage 0 only;
// FEED (may be NULL) is called between 16 KB pieces
bool slots_app_ok(const uint8_t *mem, void (*feed)(void));
// What stage 0 does: the active slot, else the main image if it is intact, else nothing
enum boot_target slots_boot_target(const uint8_t *mem, bool rollback, void (*feed)(void));

#endif
