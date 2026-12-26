// slots.c: which loader slot stage 0 starts, from every kind of damaged header and image. Built once per
// board, as stage 0 is (stage0_board.h).
#include <stdlib.h>

#include "slot_fixtures.h"

static uint8_t mem[FLASH_BYTES];
static uint8_t img[2][SLOT_IMAGE_MAX];

static void blank(void) { memset(mem, 0xFF, sizeof mem); }

static int active(void) {
    struct slots s;
    slots_scan(mem, &s);
    return s.active;
}

static uint8_t *hdr(int slot) { return mem + (SLOT_BASE(slot) - OURS_BASE) + SLOT_HEADER_OFF; }
static uint8_t *body(int slot) { return mem + (SLOT_BASE(slot) - OURS_BASE); }

static void both(uint32_t va, uint32_t vb, uint32_t len) {
    blank();
    make_loader(img[0], len, 0, va);
    make_loader(img[1], len, 1, vb);
    put_slot(mem, 0, img[0], len, va);
    put_slot(mem, 1, img[1], len, vb);
}

static void choice(void) {
    blank();
    CHECK(active() == -1);
    CHECK(slots_boot_target(mem, false, NULL) == BOOT_NONE);
    make_loader(img[0], 3000, 0, 3);
    put_slot(mem, 0, img[0], 3000, 3);
    CHECK(active() == 0);
    blank();
    make_loader(img[1], 3000, 1, 3);
    put_slot(mem, 1, img[1], 3000, 3);
    CHECK(active() == 1);
    both(3, 5, 3000);
    CHECK(active() == 1);
    both(5, 3, 3000);
    CHECK(active() == 0);
    both(4, 4, 3000);
    CHECK(active() == 0);  // a tie: A
    both(1, 0xFFFFFFFEU, 3000);
    CHECK(active() == 1);
    struct slots s;
    slots_scan(mem, &s);
    CHECK(s.slot[0].valid && s.slot[0].version == 1 && s.slot[0].length == 3000);
}

// The higher slot damaged in a way: the other one boots; with the other one erased too: nothing
static void damaged(void (*hurt)(uint8_t *m, int slot), const char *what) {
    for (int slot = 0; slot < 2; slot++) {
        both(slot ? 9 : 5, slot ? 5 : 9, 3000);  // slot SLOT is the higher
        hurt(mem, slot);
        if (active() != 1 - slot) {
            printf("  not rejected: %s in slot %c (active %d)\n", what, SLOT_NAME(slot), active());
            fails++;
        }
        CHECK(slots_boot_target(mem, false, NULL) == (slot ? BOOT_SLOT_A : BOOT_SLOT_B));
        memset(body(1 - slot), 0xFF, SLOT_SIZE);
        CHECK(active() == -1);
    }
}

static void h_crc(uint8_t *m, int s) { (void)m; body(s)[1234] ^= 0x01; }
static void h_magic(uint8_t *m, int s) { (void)m; hdr(s)[0] ^= 0x80; }
static void h_check(uint8_t *m, int s) { (void)m; hdr(s)[16] ^= 0x01; }
static void h_version0(uint8_t *m, int s) {
    (void)m;
    struct slot_header h;
    slots_make_header(&h, 0, 3000, crc32(0, body(s), 3000));
    memcpy(hdr(s), &h, sizeof h);
}
static void h_length(uint8_t *m, int s, uint32_t len) {
    (void)m;
    struct slot_header h;
    slots_make_header(&h, get32(hdr(s) + 4), len, crc32(0, body(s), len));
    memcpy(hdr(s), &h, sizeof h);
}
static void h_len0(uint8_t *m, int s) { h_length(m, s, 0); }
static void h_lenbig(uint8_t *m, int s) { h_length(m, s, SLOT_IMAGE_MAX + 4U); }
static void h_lenshort(uint8_t *m, int s) { h_length(m, s, LOADER_TAG_OFF + 4U); }
static void h_sp_low(uint8_t *m, int s) { (void)m; put32(body(s), 0x20000000U); }
static void h_sp_high(uint8_t *m, int s) { (void)m; put32(body(s), MAILBOX_ADDR + 8U); }
static void h_sp_odd(uint8_t *m, int s) { (void)m; put32(body(s), MAILBOX_ADDR - 4U); }
static void h_reset_even(uint8_t *m, int s) { (void)m; put32(body(s) + 4, SLOT_BASE(s) + 0x40U); }
static void h_reset_out(uint8_t *m, int s) { (void)m; put32(body(s) + 4, SLOT_BASE(1 - s) + 0x41U); }
static void h_tag_magic(uint8_t *m, int s) { (void)m; body(s)[LOADER_TAG_OFF] ^= 1; }
static void h_tag_version(uint8_t *m, int s) { (void)m; body(s)[LOADER_TAG_OFF + 4] ^= 1; }
static void h_erased_header(uint8_t *m, int s) { (void)m; memset(hdr(s), 0xFF, FLASH_PAGE); }
static void h_header_zero(uint8_t *m, int s) { (void)m; memset(hdr(s), 0, 20); }

// Vectors, tag and header fixed to match the damaged field, with the CRC recomputed: only the check under test fails
static void refit(int s) {
    uint32_t len = get32(hdr(s) + 8), ver = get32(hdr(s) + 4);
    struct slot_header h;
    slots_make_header(&h, ver, len, crc32(0, body(s), len));
    memcpy(hdr(s), &h, sizeof h);
}
static void v_sp_low(uint8_t *m, int s) { h_sp_low(m, s); refit(s); }
static void v_sp_high(uint8_t *m, int s) { h_sp_high(m, s); refit(s); }
static void v_sp_odd(uint8_t *m, int s) { h_sp_odd(m, s); refit(s); }
static void v_reset_even(uint8_t *m, int s) { h_reset_even(m, s); refit(s); }
static void v_reset_out(uint8_t *m, int s) { h_reset_out(m, s); refit(s); }
static void v_tag_magic(uint8_t *m, int s) { h_tag_magic(m, s); refit(s); }
static void v_tag_version(uint8_t *m, int s) { h_tag_version(m, s); refit(s); }

static void single_bits(void) {
    // Any one flipped bit in a header or its image takes the slot out, never to the other's version
    both(7, 5, 777);
    for (int w = 0; w < 5 * 32; w++) {
        hdr(0)[w / 8] ^= (uint8_t)(1U << (w % 8));
        CHECK(active() == 1);
        hdr(0)[w / 8] ^= (uint8_t)(1U << (w % 8));
    }
    CHECK(active() == 0);
    for (uint32_t i = 0; i < 777; i++) {
        body(0)[i] ^= (uint8_t)(1U << (i % 8));
        CHECK(active() == 1);
        body(0)[i] ^= (uint8_t)(1U << (i % 8));
    }
    CHECK(active() == 0);
    for (uint32_t i = 777; i < SLOT_IMAGE_MAX; i += 997) {  // past the length: not covered, not needed
        body(0)[i] ^= 0x10;
        CHECK(active() == 0);
        body(0)[i] ^= 0x10;
    }
}

static void sizes(void) {
    uint32_t sizes[] = {LOADER_TAG_OFF + 8U, LOADER_TAG_OFF + 9U, 4097, 20000, SLOT_IMAGE_MAX - 1U, SLOT_IMAGE_MAX};
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        both(2, 1, sizes[i]);
        CHECK(active() == 0);
        struct slots s;
        slots_scan(mem, &s);
        CHECK(s.slot[1].valid && s.slot[1].length == sizes[i]);
    }
}

static int fed;
static void feed(void) { fed++; }

static void boot_target(void) {
    blank();
    put_app(mem, 5000);
    CHECK(slots_boot_target(mem, false, NULL) == BOOT_APP);
    CHECK(slots_boot_target(mem, true, NULL) == BOOT_APP);
    mem[APP_BASE - OURS_BASE + 4000] ^= 1;
    CHECK(slots_boot_target(mem, false, NULL) == BOOT_NONE);
    put_app(mem, APP_MAX);  // the largest image; the feed runs between 16 KB pieces
    fed = 0;
    CHECK(slots_app_ok(mem, feed));
    CHECK(fed == (int)((APP_MAX + 0x3FFFU) / 0x4000U));
    put_app(mem, 5000);
    mem[COMMIT_PAGE - OURS_BASE + 15] ^= 0x80;  // the commit's check word
    CHECK(!slots_app_ok(mem, NULL));
    put_app(mem, 5000);
    put32(mem + (APP_BASE - OURS_BASE) + 4, APP_BASE + 0x100U);  // reset vector even
    CHECK(!slots_app_ok(mem, NULL));
    put_app(mem, 5000);
    put32(mem + (COMMIT_PAGE - OURS_BASE) + 4, APP_MAX + 4U);  // length past the main image's room
    CHECK(!slots_app_ok(mem, NULL));

    // app.bin whole where the 512 KB board's loader puts it: the lead page's reset handler lies past that page
    put_app(mem, 5000);
    put32(mem + (APP_BASE - OURS_BASE) + 4, APP_BASE + LEAD_SIZE + 0x101U);
    uint8_t *c = mem + (COMMIT_PAGE - OURS_BASE);
    put32(c + 8, crc32(0, mem + (APP_BASE - OURS_BASE), 5000));
    put32(c + 12, ~(COMMIT_MAGIC ^ 5000U ^ get32(c + 8)));
    CHECK(slots_app_ok(mem, NULL));

    // A slot beats the main image; the rollback key picks the other valid slot, never an invalid one
    both(4, 4, 3000);
    put_app(mem, 5000);
    CHECK(slots_boot_target(mem, false, NULL) == BOOT_SLOT_A);
    CHECK(slots_boot_target(mem, true, NULL) == BOOT_SLOT_B);
    both(9, 4, 3000);
    CHECK(slots_boot_target(mem, true, NULL) == BOOT_SLOT_B);
    memset(body(1), 0xFF, SLOT_SIZE);
    CHECK(slots_boot_target(mem, true, NULL) == BOOT_SLOT_A);  // nothing to roll back to
    memset(body(0), 0xFF, SLOT_SIZE);
    put_app(mem, 5000);
    CHECK(slots_boot_target(mem, true, NULL) == BOOT_APP);
}

static void images(void) {
    uint32_t v;
    uint8_t a[4000], b[4000];
    make_loader(a, 4000, 0, 6);
    make_loader(b, 4000, 1, 6);
    CHECK(slots_image_ok(a, 4000, 0, &v) && v == 6);
    CHECK(slots_image_ok(b, 4000, 1, &v) && v == 6);
    CHECK(!slots_image_ok(a, 4000, 1, &v));  // linked for A, offered for B
    CHECK(!slots_image_ok(b, 4000, 0, &v));
    CHECK(!slots_image_ok(a, SLOT_IMAGE_MAX + 1U, 0, &v));
    put32(a + LOADER_TAG_OFF + 4, 0);
    CHECK(!slots_image_ok(a, 4000, 0, &v));  // version 0 is "none"
}

int main(void) {
    choice();
    struct {
        void (*f)(uint8_t *, int);
        const char *name;
    } cases[] = {
        {h_crc, "image bit flipped"}, {h_magic, "header magic"}, {h_check, "header check"},
        {h_version0, "version 0"}, {h_len0, "length 0"}, {h_lenbig, "length past the slot"},
        {h_lenshort, "length short of the tag"}, {h_sp_low, "sp low"}, {h_sp_high, "sp in the mailbox"},
        {h_sp_odd, "sp unaligned"}, {h_reset_even, "reset vector even"}, {h_reset_out, "reset in the other slot"},
        {h_tag_magic, "tag magic"}, {h_tag_version, "tag version differs"}, {h_erased_header, "erased header"},
        {h_header_zero, "zeroed header"}, {v_sp_low, "sp low, CRC refitted"}, {v_sp_high, "sp high, refitted"},
        {v_sp_odd, "sp odd, refitted"}, {v_reset_even, "reset even, refitted"},
        {v_reset_out, "reset elsewhere, refitted"}, {v_tag_magic, "tag magic, refitted"},
        {v_tag_version, "tag version, refitted"},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) damaged(cases[i].f, cases[i].name);
    single_bits();
    sizes();
    boot_target();
    images();
    printf("%s\n", fails ? "slots: FAILED" : "slots: OK");
    return fails != 0;
}
