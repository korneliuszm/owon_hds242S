// boardmap.c: the board told by where our stage 0's tag is, over everything that can lie in those two pages.
#include "slot_fixtures.h"

static uint8_t mem[FLASH_BYTES];

static bool is_1m(void) { return boardmap_of(mem)->is_1m; }
static void noise(void) {
    for (uint32_t i = 0; i < sizeof mem; i++) mem[i] = (uint8_t)rnd();
}

static void places(void) {
    CHECK(boardmap() && !boardmap()->is_1m);  // before anything is decided
    memset(mem, 0xFF, sizeof mem);
    CHECK(!is_1m());  // neither tag: 512 KB, whose first stage 0 had none
    memset(mem, 0, sizeof mem);
    CHECK(!is_1m());
    memset(mem, 0xFF, sizeof mem);
    put_stage0_tag(mem, STAGE0_BASE_512K, 3);
    CHECK(!is_1m());
    put_stage0_tag(mem, STAGE0_BASE_1M, 4);  // both: a 512 KB scope that was sent stage0-1mb.bin as its main image
    CHECK(!is_1m());
    memset(mem, 0xFF, STAGE0_SIZE);
    CHECK(is_1m());
    for (uint32_t i = 0; i < STAGE0_SIZE; i++) mem[i] = (uint8_t)rnd();  // Owon's bootloader has that page there
    CHECK(is_1m());
    for (int bit = 0; bit < 32; bit++) {  // the magic whole or not at all
        mem[0x800U + STAGE0_TAG_OFF + (uint32_t)bit / 8U] ^= (uint8_t)(1U << (bit % 8));
        CHECK(!is_1m());
        mem[0x800U + STAGE0_TAG_OFF + (uint32_t)bit / 8U] ^= (uint8_t)(1U << (bit % 8));
    }
    CHECK(is_1m());
    for (int i = 0; i < 20; i++) {  // garbage, and an image up to 0.24: linked at 0x0800D000, code at 0x0800D7F0
        noise();
        CHECK(!is_1m());
        put_stage0_tag(mem, STAGE0_BASE_512K, 3);
        CHECK(!is_1m());
    }
    // app.bin's lead page there (lead.c): its own tag at LEAD_TAG_OFF, FF where stage 0 has its
    memset(mem + 0x800U, 0xFF, LEAD_SIZE);
    put32(mem + 0x800U + LEAD_TAG_OFF, LEAD_TAG_MAGIC);
    CHECK(!is_1m());
}

#ifdef BOARD_HDS242S_V12  // that build's slots end with bank 0, its stage 0 is version 3
#define MAX_512K 403456U
#define MAX_1M 401408U
#define VERSION_1M 3U
#else
#define MAX_512K 391168U
#define MAX_1M 389120U
#define VERSION_1M 4U
#endif

static void values(void) {
    memset(mem, 0xFF, sizeof mem);
    boardmap_init(mem);
    const struct boardmap *b = boardmap();
    CHECK(b->stage0_base == 0x0800C800U && b->app_base == 0x0800D000U && b->app_max == MAX_512K && b->rec == 0x0807D800U);
    CHECK(b->calbin == 0x0807D000U && b->panel_port == 0xFCU && b->stage0_version == 3U && !b->is_1m);
    CHECK(boardmap_stage0_version(mem, b) == 1U);  // the first build has no tag
    put_stage0_tag(mem, b->stage0_base, 2);
    CHECK(boardmap_stage0_version(mem, b) == 2U);
    memset(mem, 0xFF, STAGE0_SIZE);
    put_stage0_tag(mem, STAGE0_BASE_1M, 4);
    boardmap_init(mem);
    b = boardmap();
    CHECK(b->stage0_base == 0x0800D000U && b->app_base == 0x0800D800U && b->app_max == MAX_1M && b->rec == 0x080FD000U);
    CHECK(b->calbin == 0x080FD000U && b->panel_port == 0xFDU && b->stage0_version == VERSION_1M && b->is_1m);
    CHECK(boardmap_stage0_version(mem, b) == 4U);
}

int main(void) {
    places();
    values();
    printf("%s\n", fails ? "boardmap: FAILED" : "boardmap: OK");
    return fails != 0;
}
