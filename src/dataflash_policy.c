#include "dataflash_policy.h"

#include "dflash_layout.h"

static bool within(uint32_t addr, size_t n, uint32_t lo, uint32_t hi) { return addr >= lo && addr < hi && n <= hi - addr; }

// One range at a time: a write that runs from the ring into the test sector, or from it into a slot, is refused
bool dataflash_policy_write(uint32_t addr, size_t n) {
    return n > 0 && (within(addr, n, DF_SUPER_BASE, DF_RING_END) || within(addr, n, DF_TEST_BASE, DF_TEST_END) ||
                     within(addr, n, DF_SHOT_BASE, DF_SHOT_END) || within(addr, n, DF_REF_BASE, DF_REF_END) ||
                     within(addr, n, DF_MLOG_BASE, DF_MLOG_END) || within(addr, n, DF_DLOG_BASE, DF_DLOG_END) ||
                     within(addr, n, DF_WAVE_BASE, DF_WAVE_END) || within(addr, n, DF_GW_BASE, DF_GW_END));
}

bool dataflash_policy_erase(uint32_t addr) {
    return addr % DF_SECTOR == 0 && (within(addr, 1, DF_SUPER_BASE, DF_RING_END) || within(addr, 1, DF_TEST_BASE, DF_TEST_END) ||
                                         within(addr, 1, DF_SHOT_BASE, DF_SHOT_END) || within(addr, 1, DF_REF_BASE, DF_REF_END) ||
                                         within(addr, 1, DF_MLOG_BASE, DF_MLOG_END) || within(addr, 1, DF_DLOG_BASE, DF_DLOG_END) ||
                                         within(addr, 1, DF_WAVE_BASE, DF_WAVE_END) || within(addr, 1, DF_GW_BASE, DF_GW_END));
}
