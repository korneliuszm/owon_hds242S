// The C side reads what tools/mkinstall.py wrote (tests/test_mkinstall.py --write): slots.c and the tool agree
// on the header, the vectors, the tag, the CRC and the commit record.
#include <stdio.h>
#include <stdlib.h>

#include "slot_fixtures.h"

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    static uint8_t mem[FLASH_BYTES + 16];
    size_t n = fread(mem, 1, sizeof mem, f);
    fclose(f);
    CHECK(n == COMMIT_PAGE - STAGE0_BASE + 16);
    memset(mem + n, 0xFF, sizeof mem - n);
    struct slots s;
    slots_scan(mem, &s);
    CHECK(s.slot[0].valid && s.slot[1].valid);
    CHECK(s.slot[0].version == 4 && s.slot[1].version == 4);
    CHECK(s.slot[0].length == 3000 && s.slot[1].length == 3000);
    CHECK(s.active == 0);  // the same version: A
    CHECK(slots_app_ok(mem, NULL));
    CHECK(slots_boot_target(mem, false, NULL) == BOOT_SLOT_A);
    CHECK(slots_boot_target(mem, true, NULL) == BOOT_SLOT_B);
    CHECK(get32(mem) == MAILBOX_ADDR && (get32(mem + 4) & 1));  // stage 0's vectors
    CHECK(get32(mem) % 8 == 0 && (get32(mem) & 0x2FFE0000U) == 0x20000000U);  // Owon's bootloader's own check
    printf("%s\n", fails ? "install_image: FAILED" : "install_image: OK");
    return fails != 0;
}
