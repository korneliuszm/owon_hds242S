#include "flash_policy.h"

#include "layout.h"

static bool within(uint32_t addr, size_t n, uint32_t lo, uint32_t hi) {
    return addr >= lo && addr < hi && n <= hi - addr;
}

bool flash_policy_loader(const struct boardmap *board, uint32_t addr, size_t n) {
    return within(addr, n, board->app_base, SLOT_A_BASE) || within(addr, n, COMMIT_PAGE, COMMIT_PAGE + FLASH_PAGE);
}

bool flash_policy_app(uint32_t addr, size_t n, int slot) {
    uint32_t base = slot == 0 ? SLOT_A_BASE : SLOT_B_BASE;
    return (slot == 0 || slot == 1) && within(addr, n, base, base + SLOT_SIZE);
}
