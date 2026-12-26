// flash_policy.c: every page of either board's flash against each image's rule (layout V3). Never written, by anyone:
// Owon's bootloader, stage 0, Owon's per-unit pages. The loader writes the main image and the commit record and never a
// slot; the main image only the one slot it has armed.
#include "flash_policy.h"
#include "slot_fixtures.h"

#define BOOT_START 0x08000000U

static bool in(uint32_t a, uint32_t lo, uint32_t hi) { return a >= lo && a < hi; }

struct ends {  // written out, not from the board map: the numbers of docs/models.md
    uint32_t stage0, app, owon, top;
};

#ifdef BOARD_HDS242S_V12  // that build's slots and commit page
#define OUR_SLOT_A 0x0806F800U
#define OUR_SLOT_B 0x08077800U
#define OUR_COMMIT 0x0807F800U
#else
#define OUR_SLOT_A 0x0806C800U
#define OUR_SLOT_B 0x08074800U
#define OUR_COMMIT 0x0807C800U
#endif

static void walk(const struct boardmap *b, const struct ends *e) {
    CHECK(b->stage0_base == e->stage0 && b->app_base == e->app);
    for (uint32_t a = BOOT_START; a < 0x08100000U; a += FLASH_PAGE) {  // past a 512 KB part's end too
        bool loader = in(a, e->app, OUR_SLOT_A) || in(a, OUR_COMMIT, OUR_COMMIT + FLASH_PAGE);
        CHECK(flash_policy_loader(b, a, FLASH_PAGE) == loader);
        CHECK(flash_policy_loader(b, a, 2) == loader);
        CHECK(!flash_policy_loader(b, a - 2U, 4) || (loader && flash_policy_loader(b, a - FLASH_PAGE, 2)));  // no way in from outside
        for (int slot = -1; slot < 2; slot++) {
            uint32_t base = slot ? OUR_SLOT_B : OUR_SLOT_A;
            CHECK(flash_policy_app(a, FLASH_PAGE, slot) == (slot >= 0 && in(a, base, base + 0x8000U)));
        }
        if (a < e->stage0 + FLASH_PAGE || in(a, e->owon, e->top) || a >= OUR_COMMIT + FLASH_PAGE) {
            CHECK(!flash_policy_loader(b, a, 2) && !flash_policy_loader(b, a + FLASH_PAGE - 2U, 2));
            for (int slot = -1; slot < 2; slot++) CHECK(!flash_policy_app(a, 2, slot));
        }
    }
    // A write may not run past the end of its range
    CHECK(!flash_policy_loader(b, SLOT_A_BASE - 2U, 4) && flash_policy_loader(b, SLOT_A_BASE - 2U, 2));
    CHECK(!flash_policy_loader(b, COMMIT_PAGE + FLASH_PAGE - 2U, 4));
    CHECK(!flash_policy_loader(b, b->app_base - 2U, 4));  // from stage 0 into the image
    CHECK(!flash_policy_loader(b, SLOT_A_BASE, 2) && !flash_policy_loader(b, SLOT_B_BASE, 2));
    CHECK(!flash_policy_loader(b, b->rec, 2) && !flash_policy_app(b->rec, 2, 0) && !flash_policy_app(b->rec, 2, 1));
    CHECK(!flash_policy_app(b->stage0_base, 2, 0) && !flash_policy_app(b->stage0_base + STAGE0_SIZE - 2U, 4, 0));
}

int main(void) {
    static uint8_t mem[FLASH_BYTES];
    memset(mem, 0xFF, sizeof mem);
#ifndef BOARD_HDS242S_V12  // that build is for the 1 MB board alone
    walk(boardmap_of(mem), &(struct ends){0x0800C800U, 0x0800D000U, 0x0807D000U, 0x08080000U});
#endif
    put_stage0_tag(mem, 0x0800D000U, 4);
    const struct boardmap *m1 = boardmap_of(mem);
    walk(m1, &(struct ends){0x0800D000U, 0x0800D800U, 0x080FC000U, 0x08100000U});
    CHECK(!flash_policy_loader(m1, 0x0800D000U, FLASH_PAGE));  // the page the loader writes first on 512 KB is stage 0 here
    CHECK(!flash_policy_app(SLOT_A_BASE + SLOT_SIZE - 2U, 4, 0));  // slot A into slot B
    CHECK(!flash_policy_app(SLOT_B_BASE + SLOT_SIZE - 2U, 4, 1));  // slot B into the commit page
    CHECK(!flash_policy_app(SLOT_A_BASE - 2U, 4, 0));              // the main image's end into slot A
    CHECK(flash_policy_app(SLOT_A_BASE, 2, 0) && !flash_policy_app(SLOT_A_BASE, 2, 1));
    CHECK(flash_policy_app(SLOT_B_BASE, 2, 1) && !flash_policy_app(SLOT_B_BASE, 2, 0));
    CHECK(!flash_policy_app(SLOT_A_BASE, 2, 2) && !flash_policy_app(SLOT_A_BASE, 2, -2));
    printf("%s\n", fails ? "flash_policy: FAILED" : "flash_policy: OK");
    return fails != 0;
}
