#include "flash.h"

#include <string.h>

#include "boardmap.h"
#include "flash_policy.h"
#include "gd32f303.h"
#include "layout.h"

// FMC bank 0 (the first 512 KB, which hold all of ours on either board): GD32F30x User Manual Rev 3.4, 2.4
#define FMC_KEY0 REG32(0x40022004U)
#define FMC_STAT0 REG32(0x4002200CU)
#define FMC_CTL0 REG32(0x40022010U)
#define FMC_ADDR0 REG32(0x40022014U)
#define STAT_BUSY (1U << 0)
#define STAT_PGERR (1U << 2)
#define STAT_WPERR (1U << 4)
#define STAT_ENDF (1U << 5)
#define CTL_PG (1U << 0)
#define CTL_PER (1U << 1)
#define CTL_START (1U << 6)
#define CTL_LK (1U << 7)

// Each image gets the narrowest range it needs, fixed at build time (CMakeLists.txt sets one of these)
#if defined(FLASH_FOR_LOADER)
static bool allowed(uint32_t addr, size_t n) { return flash_policy_loader(boardmap(), addr, n); }
#elif defined(FLASH_FOR_APP)
// The one loader slot the slot writer has armed (loader_update.c)
static int armed_slot = -1;
void flash_arm_slot(int slot) { armed_slot = slot; }
static bool allowed(uint32_t addr, size_t n) { return flash_policy_app(addr, n, armed_slot); }
#else
#error "define FLASH_FOR_LOADER or FLASH_FOR_APP"
#endif

static void unlock(void) {
    if (FMC_CTL0 & CTL_LK) {
        FMC_KEY0 = 0x45670123U;
        FMC_KEY0 = 0xCDEF89ABU;
    }
    FMC_STAT0 = STAT_PGERR | STAT_WPERR | STAT_ENDF;
}

static bool done(void) {
    while (FMC_STAT0 & STAT_BUSY) {
    }
    bool ok = !(FMC_STAT0 & (STAT_PGERR | STAT_WPERR));
    FMC_STAT0 = STAT_PGERR | STAT_WPERR | STAT_ENDF;
    return ok;
}

bool flash_erase_page(uint32_t addr) {
    if (addr % FLASH_PAGE || !allowed(addr, FLASH_PAGE)) return false;
    unlock();
    FMC_CTL0 = CTL_PER;
    FMC_ADDR0 = addr;
    FMC_CTL0 = CTL_PER | CTL_START;
    bool ok = done();
    FMC_CTL0 = CTL_LK;
    for (uint32_t i = 0; ok && i < FLASH_PAGE; i += 4) ok = REG32(addr + i) == 0xFFFFFFFFU;
    return ok;
}

bool flash_program(uint32_t addr, const void *data, size_t n) {
    if (addr % 2 || n % 2 || !allowed(addr, n)) return false;
    const uint8_t *p = data;
    unlock();
    FMC_CTL0 = CTL_PG;
    bool ok = true;
    for (size_t i = 0; ok && i < n; i += 2) {
        *(volatile uint16_t *)(addr + i) = (uint16_t)(p[i] | p[i + 1] << 8);
        ok = done();
    }
    FMC_CTL0 = CTL_LK;
    return ok && memcmp((const void *)addr, data, n) == 0;
}
