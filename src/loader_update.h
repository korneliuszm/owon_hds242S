// The main image writes the loader slot that did not start this boot, from the loader it carries
// (docs/loader-and-updates.md). Hardware-free: flash goes through the ops below (flash.c on the scope, a fake in
// tests/test_loader_update.c).
// Order: the target's header page is erased first (the slot is invalid from then on), the image pages are
// erased and programmed, the image is read back against its CRC-32, and the header is programmed last. A cut
// anywhere leaves the other slot as it was, so a bootable loader always exists.
#ifndef LOADER_UPDATE_H
#define LOADER_UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "slots.h"

// With a patch, slot B's image is img[0] with the patch applied (img[1] unused, length[1] = length[0]): a list of
// (gap u16 LE from the end of the previous run, length u8, bytes). It is rebuilt a chunk at a time, so no RAM holds it.
struct lu_blob {
    const uint8_t *img[2];  // the loader linked for slot A and for slot B
    uint32_t length[2];
    const uint8_t *patch;  // NULL: img[1] is slot B's image as it is
    uint32_t patch_len;
};

struct lu_flash {
    const uint8_t *mem;  // flash as the CPU reads it from STAGE0_BASE (SLOTS_MEM)
    bool (*erase)(uint32_t addr);
    bool (*program)(uint32_t addr, const void *data, size_t n);
    void (*arm)(int slot);  // flash.c's slot guard: the one slot being written; -1 when done. May be NULL
    void (*feed)(void);     // the watchdog, between pages
    int booted;             // the slot whose loader started this boot (LU_BOOTED_*): never written (review C9)
};

#define LU_BOOTED_UNKNOWN 0  // an older loader passes no word: the slot that is not active is written, as before V11
#define LU_BOOTED_A 1
#define LU_BOOTED_B 2

enum lu_status {
    LU_CURRENT,   // the slots are as new as this image's loader (or newer)
    LU_NEEDED,    // the inactive slot gets this image's loader
    LU_BAD_BLOB,  // the embedded loader isn't a loader for its slots: never written
};

struct lu_plan {
    enum lu_status status;
    int target;             // the slot to write, when NEEDED
    uint32_t blob_version;  // the embedded loader's, 0 if bad
    struct slots slots;
};

// What would be done now. Writes nothing.
void lu_plan(const struct lu_flash *f, const struct lu_blob *b, struct lu_plan *p);
// Does it: false if the write failed or was cut (the plan's target is then invalid, the other slot untouched)
bool lu_write(const struct lu_flash *f, const struct lu_blob *b, const struct lu_plan *p);

#endif
