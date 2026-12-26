// Flash and RAM layout (V3) shared by stage 0, the loader slots, the main image and the tools (docs/loader-and-updates.md).
// The single source of truth: the linker scripts (ld/*.ld, preprocessed with this file) and tools/mkinstall.py
// read it; tools/check_layout.py compares tools/re/mcuflash.py, tools/oscupdate.py and the browser flasher's copies.
#ifndef LAYOUT_H
#define LAYOUT_H

#ifdef LINKER_SCRIPT  // the linker has no U suffix
#define UL(x) x
#else
#define UL(x) x##U
#endif

#define FLASH_PAGE UL(2048)
#define RAM_BASE UL(0x20000000)
#define MAILBOX_ADDR UL(0x2000FFF0)  // 16 bytes above every stack, kept across a jump

// Two boards, one image (docs/models.md "The 1 MB boards"): those with 512 KB, and the newer HDS242S with 1 MB, whose
// bootloader reaches a page further. Firmware asks boardmap.c for what differs, never one of these _512K/_1M names:
// FreeHDS fork for the HDS242S V12 (cmake -DFREEHDS_BOARD=HDS242S_V12, tools/oslayout.py reads this branch): the board
// is the 1 MB one, but its first install over SWD was made with the slots below the end of bank 0, before upstream had a
// 1 MB layout. That stays, so updates keep going over USB; the 512 KB names are unused by this build.
#define STAGE0_SIZE FLASH_PAGE
#define STAGE0_BASE_512K UL(0x0800C800)     // where Owon's bootloader jumps: stage 0, changed only over SWD (one page)
#define STAGE0_BASE_1M UL(0x0800D000)
#define APP_BASE_512K (STAGE0_BASE_512K + STAGE0_SIZE)  // where the loader puts what it is sent, and starts it
#define APP_BASE_1M (STAGE0_BASE_1M + STAGE0_SIZE)
#define OWON_PAGES_BASE_512K UL(0x0807D000)  // Owon's per-unit pages (upgrade flag, record, calibration): never ours
#define OWON_PAGES_BASE_1M UL(0x080FC000)
#define OWON_REC_512K UL(0x0807D800)        // the unit record (model at +0x3C)
#define OWON_REC_1M UL(0x080FD000)
#define FLASH_TOP_512K UL(0x08080000)
#define FLASH_TOP_1M UL(0x08100000)
#define CALBIN_SIZE UL(12288)               // CAL.BIN on the drive: the last 12 KB of flash, read only
#define OURS_BASE STAGE0_BASE_512K          // the lowest page of ours on either board: where MEM (slots.h) starts

// Layout V3 (docs/plan-layout-v3.md): stage 0, then the main image in the zero-wait flash, then the two loader slots
// below the commit page. All of it in the first 512 KB, the only bank flash.c drives; from here on the same on both boards
#ifdef BOARD_HDS242S_V12
#define COMMIT_PAGE UL(0x0807F800)  // commit record, the last page of bank 0 (the V12's SWD install put it there)
#else
#define COMMIT_PAGE UL(0x0807C800)  // commit record, written last by an update (the same page since V1)
#endif
#define SLOT_SIZE UL(0x8000)        // a loader slot (32 KB, 48 KB in V2): image pages, then the header page
#define SLOT_B_BASE (COMMIT_PAGE - SLOT_SIZE)
#define SLOT_A_BASE (SLOT_B_BASE - SLOT_SIZE)
#define APP_MAX_512K (SLOT_A_BASE - APP_BASE_512K)
#define APP_MAX_1M (SLOT_A_BASE - APP_BASE_1M)
#define SLOT_IMAGE_MAX (SLOT_SIZE - FLASH_PAGE)  // the header page is the slot's last
#define SLOT_HEADER_OFF SLOT_IMAGE_MAX
#define LOADER_TAG_OFF UL(0x100)    // a loader image's tag sits here, after its vector table (ld/loader.ld)
#define FLASH_END (COMMIT_PAGE + FLASH_PAGE)  // the end of ours (on the 512 KB boards Owon's per-unit pages follow)
// GD32F30x: only the first 256 KB of flash run without wait states, reads beyond cost a long delay (manual 2.1)
#define FLASH_ZERO_WAIT_END UL(0x08040000)

// app.bin is a lead page, then the image, linked for one place on both boards. On 512 KB the file goes to APP_BASE_512K
// whole and starts through the lead page's vectors; on 1 MB stage 0 has that page and the tools leave the lead page out
#define LEAD_SIZE FLASH_PAGE
#define APP_LINK_BASE (APP_BASE_512K + LEAD_SIZE)
#define APP_LINK_END SLOT_A_BASE  // it ends below slot A
#define LEAD_TAG_OFF UL(0x10)     // struct lead_tag in the lead page: this file suits both boards
#define APP_TAG_OFF UL(0x100)     // struct app_tag in the image, after its vector table: where it is linked

// Stage 0 carries a version tag at a fixed page offset (ld/stage0.ld.in); a stage 0 without it counts as version 1
#define STAGE0_TAG_OFF UL(0x7F0)
// The main image writes loader slots only under a stage 0 this new: an older one looks for them elsewhere (on 1 MB, 3 is
// the first try's, PR #11, whose slots lay 12 KB higher)
#define STAGE0_VERSION_512K 3
#ifdef BOARD_HDS242S_V12
#define STAGE0_VERSION_1M 3  // the V12 build's stage 0, installed by SWD in 2026-12 (slots above)
#else
#define STAGE0_VERSION_1M 4
#endif
#define LAYOUT_NUMBER 3  // :LOADer:LAYout? tells which layout a loader serves

#define LOADER_VERSION_DEFAULT 29 // cmake -DLOADER_VERSION=n overrides; bump with every loader change

#ifndef LINKER_SCRIPT

#include <stdint.h>

#ifndef LOADER_VERSION
#define LOADER_VERSION LOADER_VERSION_DEFAULT
#endif

_Static_assert(OURS_BASE % FLASH_PAGE == 0 && SLOT_SIZE % FLASH_PAGE == 0 && APP_LINK_BASE % FLASH_PAGE == 0, "pages");
_Static_assert(APP_LINK_BASE == APP_BASE_1M, "the image is linked where the 1 MB board's loader puts it");
#ifdef BOARD_HDS242S_V12
_Static_assert(FLASH_END <= OWON_PAGES_BASE_1M && FLASH_END <= UL(0x08080000), "ours: bank 0, below Owon's pages");
#else
_Static_assert(FLASH_END <= OWON_PAGES_BASE_512K && FLASH_END <= OWON_PAGES_BASE_1M, "ours: below Owon's pages");
#endif

// 16 bytes above both stacks, kept across a jump: [0] MAILBOX_LOADER or _UART, [1] its complement
#define MAILBOX ((volatile uint32_t *)MAILBOX_ADDR)
#define MAILBOX_LOADER 0x4C4F4144U       // "LOAD": stay in the loader (asked over USB)
#define MAILBOX_LOADER_UART 0x4C4F4155U  // "LOAU": the same, asked over USART0; an older loader ignores it
#define MAILBOX_LOADER_DRY 0x4C4F4154U   // "LOAT": a rehearsal, the loader writes no flash (the loaders still know it)
#define MAILBOX_FROM_A 0x4C445241U       // "LDRA": loader V11 on, to the main image: slot A's loader started this boot
#define MAILBOX_FROM_B 0x4C445242U       // "LDRB": the same for slot B (review C9)

#define COMMIT_MAGIC 0x4F53434CU  // "OSCL"

struct commit {  // at COMMIT_PAGE
    uint32_t magic;
    uint32_t length;  // bytes from the board's app base
    uint32_t crc;     // CRC-32 (zlib) of those bytes
    uint32_t check;   // ~(magic ^ length ^ crc)
};

#define SLOT_MAGIC 0x4F534C53U  // "OSLS"

struct slot_header {  // at SLOT_x_BASE + SLOT_HEADER_OFF: erased first, programmed last by a slot write
    uint32_t magic;
    uint32_t version;  // the loader's LOADER_VERSION (1 or more); the higher valid slot boots, A on a tie
    uint32_t length;   // bytes of the loader image from the slot's base
    uint32_t crc;      // CRC-32 (zlib) of those bytes
    uint32_t check;    // ~(magic ^ version ^ length ^ crc)
};

#define STAGE0_TAG_MAGIC 0x4F535330U  // "OSS0"

struct stage0_tag {  // at STAGE0_TAG_OFF in a stage 0 of version 2 or later; its place tells the board (boardmap.c)
    uint32_t magic;
    uint32_t version;
};

#define LEAD_TAG_MAGIC 0x4F534C50U  // "OSLP"
#define LEAD_VERSION 1U

struct lead_tag {  // at LEAD_TAG_OFF in app.bin's lead page (lead.c)
    uint32_t magic;
    uint32_t version;  // LEAD_VERSION: LEAD_SIZE bytes, then the image
    uint32_t link;     // the image's address, APP_LINK_BASE
};

#define APP_TAG_MAGIC 0x4F534154U  // "OSAT"

struct app_tag {  // at APP_TAG_OFF in the image (lead.c): none in images up to 0.24
    uint32_t magic;
    uint32_t link;  // APP_LINK_BASE
};

#define LOADER_TAG_MAGIC 0x4F534C54U  // "OSLT"

struct loader_tag {  // at LOADER_TAG_OFF in every loader image (loader.c): its own version, as the slot header's
    uint32_t magic;
    uint32_t version;
};

#endif
#endif
