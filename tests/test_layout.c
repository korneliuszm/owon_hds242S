// The layout's relationships as compile-time checks of layout.h: a change that breaks one fails this test's build.
#include <stdio.h>

#include "layout.h"

#ifdef BOARD_HDS242S_V12
_Static_assert(STAGE0_BASE == 0x0800D000U, "stage 0 stays where the V12 bootloader jumps");
_Static_assert(FLASH_END == 0x08080000U && FLASH_END <= OWON_PAGES_BASE, "ours ends with flash bank 0");
_Static_assert(OWON_PAGES_BASE == 0x080FC000U && OWON_REC_ADDR == 0x080FD000U, "Owon's pages on the 1 MB board");
_Static_assert(SLOT_A_BASE == 0x0806F800U && SLOT_B_BASE == 0x08077800U && APP_MAX == 0x62000U, "the V12 addresses");
_Static_assert(FLASH_ZERO_WAIT_END - APP_BASE == 0x32800U, "202 KB of zero-wait flash from the main image's base");
#else
_Static_assert(STAGE0_BASE == 0x0800C800U, "stage 0 stays where Owon's bootloader jumps");
_Static_assert(FLASH_END == 0x0807D000U && FLASH_END == OWON_PAGES_BASE, "Owon's per-unit pages start here: never ours");
_Static_assert(SLOT_A_BASE == 0x0806C800U && SLOT_B_BASE == 0x08074800U && APP_MAX == 0x5F800U, "the layout V3 addresses");
// the fast flash: the main image starts right after stage 0, the first 256 KB are the code area
_Static_assert(FLASH_ZERO_WAIT_END - APP_BASE == 0x33000U, "204 KB of zero-wait flash from the main image's base");
#endif
_Static_assert(CALBIN_BASE >= OWON_PAGES_BASE && CALBIN_BASE + CALBIN_SIZE == FLASH_TOP, "CAL.BIN: Owon's last 12 KB");
_Static_assert(APP_BASE == STAGE0_BASE + STAGE0_SIZE, "the main image follows stage 0");
_Static_assert(APP_BASE + APP_MAX == SLOT_A_BASE, "the main image ends at slot A");
_Static_assert(SLOT_A_BASE + SLOT_SIZE == SLOT_B_BASE && SLOT_B_BASE + SLOT_SIZE == COMMIT_PAGE, "A, B, the commit page");
_Static_assert(COMMIT_PAGE + FLASH_PAGE == FLASH_END, "ours ends with the commit page");
_Static_assert(SLOT_HEADER_OFF + FLASH_PAGE == SLOT_SIZE, "the header page is the slot's last");
_Static_assert(LAYOUT_NUMBER == 3 && STAGE0_VERSION == LAYOUT_NUMBER, "stage 0's tag names the layout it serves");
_Static_assert(STAGE0_TAG_OFF + sizeof(struct stage0_tag) <= STAGE0_SIZE, "the tag sits inside the stage 0 page");
_Static_assert(STAGE0_TAG_OFF % 16 == 0, "the tag is aligned");

int main(void) {
    printf("layout: image %#x-%#x (%u KB), slots A %#x B %#x, commit %#x\n", APP_BASE, APP_BASE + APP_MAX,
           (unsigned)APP_MAX / 1024U, SLOT_A_BASE, SLOT_B_BASE, COMMIT_PAGE);
    printf("layout constants: OK\n");
    return 0;
}
