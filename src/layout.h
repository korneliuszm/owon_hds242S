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

// The board (cmake -DFREEHDS_BOARD=...): HDS25S and the V8 HDS200 boards by default, or BOARD_HDS242S_V12, the newer
// HDS242S board (GD32F303VGT6, 1 MB, stock V11/V12: hds242s/docs/port-v12-differences.md). Its bootloader jumps to
// 0x0800D000 and its per-unit pages sit at the top of the 1 MB. Everything of ours stays in flash bank 0 (the first
// 512 KB), the only bank flash.c drives. tools/oslayout.py reads the branch FREEHDS_BOARD names.
#ifdef BOARD_HDS242S_V12
#define STAGE0_BASE UL(0x0800D000)      // where the V12 bootloader jumps
#define COMMIT_PAGE UL(0x0807F800)      // the last page of bank 0
#define OWON_PAGES_BASE UL(0x080FC000)  // Owon's upgrade flag page, then the unit record and calibration: never ours
#define OWON_REC_ADDR UL(0x080FD000)    // the unit record (model at +0x3C)
#define FLASH_TOP UL(0x08100000)
#else
#define STAGE0_BASE UL(0x0800C800)      // stage 0: changed only over SWD (one page)
#define COMMIT_PAGE UL(0x0807C800)      // commit record, written last by an update (the same page since V1)
#define OWON_PAGES_BASE UL(0x0807D000)  // Owon's per-unit pages (upgrade flag, record, calibration): never ours
#define OWON_REC_ADDR UL(0x0807D800)
#define FLASH_TOP UL(0x08080000)
#endif
#define CALBIN_SIZE UL(12288)           // CAL.BIN on the drive: the last 12 KB of flash, read only
#define CALBIN_BASE (FLASH_TOP - CALBIN_SIZE)

// Layout V3 (docs/plan-layout-v3.md): stage 0, then the main image in the zero-wait flash, then the two loader slots
// below the commit page. Owon's bootloader jumps to STAGE0_BASE; page-aligned, in this order:
#define STAGE0_SIZE FLASH_PAGE
#define SLOT_SIZE UL(0x8000)        // a loader slot (32 KB, 48 KB in V2): image pages, then the header page
#define SLOT_B_BASE (COMMIT_PAGE - SLOT_SIZE)
#define SLOT_A_BASE (SLOT_B_BASE - SLOT_SIZE)
#define APP_BASE (STAGE0_BASE + STAGE0_SIZE)  // main image: vector table first
#define APP_MAX (SLOT_A_BASE - APP_BASE)
#define SLOT_IMAGE_MAX (SLOT_SIZE - FLASH_PAGE)  // the header page is the slot's last
#define SLOT_HEADER_OFF SLOT_IMAGE_MAX
#define LOADER_TAG_OFF UL(0x100)    // a loader image's tag sits here, after its vector table (ld/loader.ld)
#define FLASH_END (COMMIT_PAGE + FLASH_PAGE)  // the end of ours (on the V8 boards Owon's per-unit pages follow)
// GD32F30x: only the first 256 KB of flash run without wait states, reads beyond cost a long delay (manual 2.1)
#define FLASH_ZERO_WAIT_END UL(0x08040000)

#define APP_LINK_BASE APP_BASE  // where the main image is linked: it ends below slot A
#define APP_LINK_END SLOT_A_BASE

// Stage 0 carries a version tag at a fixed page offset (ld/stage0.ld.in); a stage 0 without it counts as version 1
#define STAGE0_TAG_OFF UL(0x7F0)
#define STAGE0_VERSION 3  // the layout it serves: the main image writes loader slots only under a stage 0 this new
#define LAYOUT_NUMBER 3  // :LOADer:LAYout? tells which layout a loader serves

#define LOADER_VERSION_DEFAULT 28 // cmake -DLOADER_VERSION=n overrides; bump with every loader change

#ifndef LINKER_SCRIPT

#include <stdint.h>

#ifndef LOADER_VERSION
#define LOADER_VERSION LOADER_VERSION_DEFAULT
#endif

_Static_assert(STAGE0_BASE % FLASH_PAGE == 0 && SLOT_SIZE % FLASH_PAGE == 0 && APP_BASE % FLASH_PAGE == 0, "pages");
_Static_assert(FLASH_END <= OWON_PAGES_BASE && FLASH_END <= UL(0x08080000), "ours: bank 0, below Owon's pages");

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
    uint32_t length;  // bytes from APP_BASE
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

struct stage0_tag {  // at STAGE0_BASE + STAGE0_TAG_OFF in a stage 0 of version 2 or later
    uint32_t magic;
    uint32_t version;
};

#define LOADER_TAG_MAGIC 0x4F534C54U  // "OSLT"

struct loader_tag {  // at LOADER_TAG_OFF in every loader image (loader.c): its own version, as the slot header's
    uint32_t magic;
    uint32_t version;
};

#endif
#endif
