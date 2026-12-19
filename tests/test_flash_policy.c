// flash_policy.c: every address of the part against each image's rule (layout V3). Never written, by anyone: Owon's
// bootloader, the per-unit pages from OWON_PAGES_BASE (layout.h FLASH_TOP is the end of the part); the loader writes the main image and the commit record and never a
// slot; the main image only the one slot it has armed; stage 0 by no image (only over SWD).
#include "flash_policy.h"
#include "slot_fixtures.h"

#define BOOT_START 0x08000000U

static bool in(uint32_t a, uint32_t lo, uint32_t hi) { return a >= lo && a < hi; }

int main(void) {
    for (uint32_t a = BOOT_START; a < FLASH_TOP; a += FLASH_PAGE) {
        bool loader = in(a, APP_BASE, SLOT_A_BASE) || in(a, COMMIT_PAGE, COMMIT_PAGE + FLASH_PAGE);
        CHECK(flash_policy_loader(a, FLASH_PAGE) == loader);
        CHECK(flash_policy_loader(a, 2) == loader);
        for (int slot = -1; slot < 2; slot++) {
            bool want = slot >= 0 && in(a, SLOT_BASE(slot), SLOT_BASE(slot) + SLOT_SIZE);
            CHECK(flash_policy_app(a, FLASH_PAGE, slot) == want);
        }
        // never, whatever the slot: the bootloader, stage 0, the per-unit pages
        if (a < STAGE0_BASE + STAGE0_SIZE || a >= FLASH_END) {
            CHECK(!flash_policy_loader(a, 2));
            for (int slot = -1; slot < 2; slot++) CHECK(!flash_policy_app(a, 2, slot));
        }
    }
    // A write may not run past the end of its range
    CHECK(!flash_policy_loader(SLOT_A_BASE - 2U, 4));
    CHECK(flash_policy_loader(SLOT_A_BASE - 2U, 2));
    CHECK(!flash_policy_loader(COMMIT_PAGE + FLASH_PAGE - 2U, 4));
    CHECK(!flash_policy_loader(APP_BASE - 2U, 4));  // from stage 0 into the image
    CHECK(!flash_policy_loader(SLOT_A_BASE, 2) && !flash_policy_loader(SLOT_B_BASE, 2));
    CHECK(!flash_policy_app(SLOT_A_BASE + SLOT_SIZE - 2U, 4, 0));  // slot A into slot B
    CHECK(!flash_policy_app(SLOT_B_BASE + SLOT_SIZE - 2U, 4, 1));  // slot B into the commit page
    CHECK(!flash_policy_app(SLOT_A_BASE - 2U, 4, 0));              // the main image's end into slot A
    CHECK(!flash_policy_app(STAGE0_BASE, 2, 0));
    CHECK(!flash_policy_app(STAGE0_BASE + STAGE0_SIZE - 2U, 4, 0));
    CHECK(flash_policy_app(SLOT_A_BASE, 2, 0) && !flash_policy_app(SLOT_A_BASE, 2, 1));
    CHECK(flash_policy_app(SLOT_B_BASE, 2, 1) && !flash_policy_app(SLOT_B_BASE, 2, 0));
    CHECK(!flash_policy_app(SLOT_A_BASE, 2, 2) && !flash_policy_app(SLOT_A_BASE, 2, -2));
    CHECK(!flash_policy_app(OWON_PAGES_BASE, 2, 0) && !flash_policy_app(OWON_REC_ADDR, 2, 1));
    CHECK(!flash_policy_loader(OWON_PAGES_BASE, 2) && !flash_policy_loader(FLASH_TOP - 2U, 2));
    CHECK(!flash_policy_app(0x0807D000U, 2, 0) && !flash_policy_loader(0x080FD000U, 2));
    printf("%s\n", fails ? "flash_policy: FAILED" : "flash_policy: OK");
    return fails != 0;
}
