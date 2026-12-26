// The layout's relationships as compile-time checks of layout.h: a change that breaks one fails this test's build.
#include <stdio.h>

#include "layout.h"

#ifdef BOARD_HDS242S_V12  // this fork's build: the 1 MB board, its slots and commit page at the end of bank 0
_Static_assert(STAGE0_BASE_1M == 0x0800D000U, "stage 0 stays where the V12 bootloader jumps");
_Static_assert(FLASH_END == 0x08080000U && FLASH_END <= OWON_PAGES_BASE_1M, "ours ends with flash bank 0");
_Static_assert(OWON_PAGES_BASE_1M == 0x080FC000U && OWON_REC_1M == 0x080FD000U, "Owon's records");
_Static_assert(SLOT_A_BASE == 0x0806F800U && SLOT_B_BASE == 0x08077800U && COMMIT_PAGE == 0x0807F800U, "the V12 addresses");
_Static_assert(APP_BASE_1M == 0x0800D800U && APP_MAX_1M == 0x62000U && STAGE0_VERSION_1M == 3, "the V12's main image");
_Static_assert(APP_LINK_BASE == APP_BASE_1M, "linked where the V12's loader puts it");
_Static_assert(FLASH_ZERO_WAIT_END - APP_LINK_BASE == 0x32800U, "202 KB of zero-wait flash from the main image's link");
_Static_assert(LEAD_TAG_OFF + sizeof(struct lead_tag) <= STAGE0_TAG_OFF, "the lead page's tag is never stage 0's");
_Static_assert(APP_TAG_OFF >= 55U * 4U, "the image's tag comes after its vector table");
#else
_Static_assert(STAGE0_BASE_512K == 0x0800C800U && STAGE0_BASE_1M == 0x0800D000U, "stage 0 stays where Owon's bootloaders jump");
_Static_assert(FLASH_END == 0x0807D000U && FLASH_END == OWON_PAGES_BASE_512K, "Owon's per-unit pages start here: never ours");
_Static_assert(OWON_REC_512K == 0x0807D800U && OWON_PAGES_BASE_1M == 0x080FC000U && OWON_REC_1M == 0x080FD000U, "Owon's records");
_Static_assert(SLOT_A_BASE == 0x0806C800U && SLOT_B_BASE == 0x08074800U && COMMIT_PAGE == 0x0807C800U, "V3's, on both boards");
_Static_assert(APP_BASE_512K == 0x0800D000U && APP_MAX_512K == 0x5F800U, "where every released loader puts the main image");
_Static_assert(APP_BASE_1M == 0x0800D800U && APP_MAX_1M == 0x5F000U, "the 1 MB board's main image");
_Static_assert(APP_LINK_BASE == APP_BASE_1M && APP_LINK_BASE == APP_BASE_512K + LEAD_SIZE, "one link serves both");
// the fast flash: the first 256 KB are the code area
_Static_assert(FLASH_ZERO_WAIT_END - APP_LINK_BASE == 0x32800U, "202 KB of zero-wait flash from the main image's link");
_Static_assert(LEAD_TAG_OFF + sizeof(struct lead_tag) <= STAGE0_TAG_OFF, "the lead page's tag is never stage 0's");
_Static_assert(APP_TAG_OFF >= 55U * 4U, "the image's tag comes after its vector table");
#endif
_Static_assert(SLOT_A_BASE + SLOT_SIZE == SLOT_B_BASE && SLOT_B_BASE + SLOT_SIZE == COMMIT_PAGE, "A, B, the commit page");
_Static_assert(COMMIT_PAGE + FLASH_PAGE == FLASH_END, "ours ends with the commit page");
_Static_assert(SLOT_HEADER_OFF + FLASH_PAGE == SLOT_SIZE, "the header page is the slot's last");
#ifndef BOARD_HDS242S_V12  // that build's stage 0 is 3, asserted above
_Static_assert(STAGE0_VERSION_1M == 4, "the tags on units, and 1 MB past PR #11's");
#endif
_Static_assert(LAYOUT_NUMBER == 3 && STAGE0_VERSION_512K == 3, "the tags on units");
_Static_assert(STAGE0_TAG_OFF + sizeof(struct stage0_tag) <= STAGE0_SIZE, "the tag sits inside the stage 0 page");
_Static_assert(STAGE0_TAG_OFF % 16 == 0, "the tag is aligned");

int main(void) {
    printf("layout: link %#x-%#x, slots A %#x B %#x, commit %#x\n", APP_LINK_BASE, APP_LINK_END, SLOT_A_BASE, SLOT_B_BASE, COMMIT_PAGE);
    printf("layout constants: OK\n");
    return 0;
}
