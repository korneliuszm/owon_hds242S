#include "boardmap.h"

#include "fpga_regs.h"

static const struct boardmap boards[2] = {
    {STAGE0_BASE_512K, STAGE0_VERSION_512K, APP_BASE_512K, APP_MAX_512K, OWON_REC_512K, FLASH_TOP_512K - CALBIN_SIZE,
     FPGA_PANEL, false},
    {STAGE0_BASE_1M, STAGE0_VERSION_1M, APP_BASE_1M, APP_MAX_1M, OWON_REC_1M, FLASH_TOP_1M - CALBIN_SIZE,
     FPGA_PANEL_1M, true},
};
_Static_assert(FLASH_TOP_512K - CALBIN_SIZE >= OWON_PAGES_BASE_512K && FLASH_TOP_1M - CALBIN_SIZE >= OWON_PAGES_BASE_1M,
               "CAL.BIN holds Owon's pages alone");

const struct boardmap *boardmap_now = &boards[0];

static uint32_t rd32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool tag_at(const uint8_t *mem, uint32_t base) {
    return rd32(mem + (base - OURS_BASE) + STAGE0_TAG_OFF) == STAGE0_TAG_MAGIC;
}

const struct boardmap *boardmap_of(const uint8_t *mem) {
    return &boards[tag_at(mem, STAGE0_BASE_1M) && !tag_at(mem, STAGE0_BASE_512K)];
}

uint32_t boardmap_stage0_version(const uint8_t *mem, const struct boardmap *b) {
    const uint8_t *t = mem + (b->stage0_base - OURS_BASE) + STAGE0_TAG_OFF;
    return tag_at(mem, b->stage0_base) ? rd32(t + 4) : 1U;
}

void boardmap_init(const uint8_t *mem) { boardmap_now = boardmap_of(mem); }
